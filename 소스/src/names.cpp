#include "names.h"
#include <cwctype>

namespace ln {

static bool Reserved(const wstring& comp) {
    wstring s = comp.substr(0, comp.find(L'.'));
    while (!s.empty() && s.back() == L' ') s.pop_back();
    s = Lower(s);
    if (s == L"con" || s == L"prn" || s == L"aux" || s == L"nul" || s == L"conin$" || s == L"conout$") return true;
    if (s.size() == 4 && (s.compare(0, 3, L"com") == 0 || s.compare(0, 3, L"lpt") == 0))
        return (s[3] >= L'1' && s[3] <= L'9') || s[3] == L'\u00b9' || s[3] == L'\u00b2' || s[3] == L'\u00b3';
    return false;
}

NameResult SafeRelative(const wstring& raw, wstring& out) {
    out.clear();
    wstring s = raw;
    // 맥에서 만든 이름은 자모가 풀려 있어(NFD) 한 글자로 합친다.
    if (!IsNormalizedString(NormalizationC, s.c_str(), (int)s.size())) {
        int n = NormalizeString(NormalizationC, s.c_str(), (int)s.size(), nullptr, 0);
        if (n > 0) { wstring t(n, 0); n = NormalizeString(NormalizationC, s.c_str(), (int)s.size(), &t[0], n); if (n > 0) { t.resize(n); s = t; } }
    }
    for (auto& c : s) if (c == L'/') c = L'\\';
    if (!s.empty() && s[0] == L'\\') return NameResult::Outside;                         // \폴더, \\서버
    if (s.size() >= 2 && s[1] == L':' && ((s[0] | 32) >= L'a' && (s[0] | 32) <= L'z')) return NameResult::Outside;   // C:
    for (size_t i = 0; i <= s.size();) {
        size_t j = s.find(L'\\', i);
        if (j == wstring::npos) j = s.size();
        wstring c = s.substr(i, j - i);
        i = j + 1;
        // ". ." 처럼 윈도우가 .. 으로 읽을 수 있는 이름도 막는다.
        wstring t = c;
        while (!t.empty() && t.back() == L' ') t.pop_back();
        if (t.empty() && c.empty()) continue;
        if (t == L".") continue;
        if (t == L"..") return NameResult::Outside;
        for (auto& ch : c) if (ch < 32 || wcschr(L"<>:\"|?*", ch)) ch = L'_';
        for (size_t k = c.size(); k > 0 && (c[k - 1] == L'.' || c[k - 1] == L' '); k--) c[k - 1] = L'_';
        if (Reserved(c)) c = L"_" + c;
        if (!out.empty()) out += L'\\';
        out += c;
    }
    return out.empty() ? NameResult::Empty : NameResult::Ok;
}

static bool Digits(const wstring& s) {
    if (s.empty()) return false;
    for (auto c : s) if (c < L'0' || c > L'9') return false;
    return true;
}
static wstring ExtOf(const wstring& p) {
    wstring n = NameOf(p);
    size_t i = n.find_last_of(L'.');
    return i == wstring::npos ? L"" : Lower(n.substr(i + 1));
}
static wstring CutExt(const wstring& p) { size_t i = p.find_last_of(L'.'); return i == wstring::npos ? p : p.substr(0, i); }

static const wchar_t* const kExts[] = {L"zip", L"zipx", L"7z", L"rar", L"tar", L"gz", L"tgz", L"bz2", L"tbz", L"tbz2", L"xz", L"txz",
    L"zst", L"tzst", L"lzma", L"z", L"taz", L"cab", L"iso", L"lzh", L"lha", L"arj"};

bool IsArchiveName(const wstring& p) {
    wstring e = ExtOf(p);
    for (auto k : kExts) if (e == k) return true;
    if (e.size() == 3 && Digits(e)) return IsArchiveName(CutExt(p)) || e == L"001";
    if (e.size() == 3 && (e[0] == L'r' || e[0] == L'z') && Digits(e.substr(1))) return true;
    return false;
}

wstring FirstVolume(const wstring& p) {
    wstring e = ExtOf(p), base = CutExt(p);
    auto exists = [](const wstring& f) { return Attr(f) != INVALID_FILE_ATTRIBUTES; };
    if (e == L"rar") {
        size_t k = Lower(base).rfind(L".part");
        if (k != wstring::npos && Digits(base.substr(k + 5))) {
            size_t w = base.size() - k - 5;
            for (size_t width : {w, (size_t)1, (size_t)2, (size_t)3}) {
                wstring f = base.substr(0, k + 5) + wstring(width - 1, L'0') + L"1." + p.substr(p.size() - 3);
                if (exists(f)) return f;
            }
        }
    } else if (e.size() == 3 && Digits(e) && e != L"001") {
        if (exists(base + L".001")) return base + L".001";
    } else if (e.size() == 3 && Digits(e.substr(1))) {
        if (e[0] == L'r' && exists(base + L".rar")) return base + L".rar";
        if (e[0] == L'z' && exists(base + L".zip")) return base + L".zip";
    }
    return p;
}

wstring ArchiveBase(const wstring& path) {
    wstring n = NameOf(path), e = ExtOf(n);
    if (e.size() == 3 && Digits(e)) { n = CutExt(n); e = ExtOf(n); }
    if (IsArchiveName(L"x." + e) && n.size() > e.size() + 1) n = CutExt(n);
    if (e == L"gz" || e == L"bz2" || e == L"xz" || e == L"zst" || e == L"lzma" || e == L"z") { if (ExtOf(n) == L"tar") n = CutExt(n); }
    if (e == L"rar") { size_t k = Lower(n).rfind(L".part"); if (k != wstring::npos && k > 0 && Digits(n.substr(k + 5))) n.resize(k); }
    wstring out;
    return SafeRelative(n, out) == NameResult::Ok ? out : L"압축풀기";
}

bool IsTarStream(const wstring& path, const wstring& inner) {
    wstring e = ExtOf(path);
    for (auto k : {L"tgz", L"tbz", L"tbz2", L"txz", L"tzst", L"taz"}) if (e == k) return true;
    return ExtOf(inner) == L"tar" || ExtOf(CutExt(path)) == L"tar";
}

bool LooksUtf8(const std::string& s) {
    return s.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), (int)s.size(), nullptr, 0) > 0;
}
}
