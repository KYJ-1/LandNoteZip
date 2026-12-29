#include "Common/Common.h"
#include "Common/MyInitGuid.h"
#include "Common/MyCom.h"
#include "7zip/Archive/IArchive.h"
#include "7zip/IPassword.h"
#include "7zip/ICoder.h"
#include "7zip/Common/StreamBinder.h"
#include "Windows/PropVariant.h"
#include "engine.h"
#include "names.h"
#include <algorithm>
#include <map>
#include <set>
#include <thread>

Z7_DEFINE_GUID(CLSID_CArchiveHandler, k_7zip_GUID_Data1, k_7zip_GUID_Data2, k_7zip_GUID_Data3_Common, 0x10, 0, 0, 1, 0x10, 0, 0, 0);
STDAPI CreateArchiver(const GUID* clsid, const GUID* iid, void** outObject);
STDAPI GetHandlerProperty2(UInt32 formatIndex, PROPID propID, PROPVARIANT* value);
STDAPI GetNumberOfFormats(UINT32* numFormats);
STDAPI GetIsArc(UInt32 formatIndex, Func_IsArc* isArc);

namespace ln {
using NWindows::NCOM::CPropVariant;
namespace Op = NArchive::NExtract::NOperationResult;

static wstring Str(const wchar_t* s) { return s ? wstring(s) : wstring(); }

static wstring HrText(HRESULT hr) {
    if (hr == E_OUTOFMEMORY) return L"메모리가 부족합니다";
    if (hr == E_ABORT) return L"취소했습니다";
    if (hr == E_NOTIMPL) return L"지원하지 않는 방식입니다";
    if (HRESULT_FACILITY(hr) == FACILITY_WIN32) return ErrorText((DWORD)hr & 0xFFFF);
    wchar_t b[64]; swprintf(b, 64, L"처리하지 못했습니다 (0x%08X)", (unsigned)hr);
    return b;
}

// ---------------------------------------------------------------- 형식 목록
struct Format { UInt32 index; wstring name; std::vector<wstring> exts; std::vector<std::string> sigs; UInt32 offset, flags; Func_IsArc isArc; GUID id; };

static const std::vector<Format>& Formats() {
    static const std::vector<Format> list = [] {
        std::vector<Format> v;
        UINT32 n = 0; GetNumberOfFormats(&n);
        for (UInt32 i = 0; i < n; i++) {
            Format f{}; f.index = i;
            { CPropVariant p; GetHandlerProperty2(i, NArchive::NHandlerPropID::kName, &p); if (p.vt == VT_BSTR) f.name = p.bstrVal; }
            { CPropVariant p; GetHandlerProperty2(i, NArchive::NHandlerPropID::kClassID, &p); if (p.vt == VT_BSTR) memcpy(&f.id, p.bstrVal, sizeof(GUID)); }
            { CPropVariant p; GetHandlerProperty2(i, NArchive::NHandlerPropID::kExtension, &p);
              if (p.vt == VT_BSTR) { wstring s = p.bstrVal, t; for (auto c : s + L" ") if (c == L' ') { if (!t.empty()) f.exts.push_back(t); t.clear(); } else t += c; } }
            { CPropVariant p; GetHandlerProperty2(i, NArchive::NHandlerPropID::kSignature, &p);
              if (p.vt == VT_BSTR) f.sigs.emplace_back((const char*)p.bstrVal, SysStringByteLen(p.bstrVal)); }
            { CPropVariant p; GetHandlerProperty2(i, NArchive::NHandlerPropID::kMultiSignature, &p);
              if (p.vt == VT_BSTR) { std::string s((const char*)p.bstrVal, SysStringByteLen(p.bstrVal));
                for (size_t k = 0; k < s.size();) { size_t len = (BYTE)s[k++]; if (!len || k + len > s.size()) break; f.sigs.push_back(s.substr(k, len)); k += len; } } }
            { CPropVariant p; GetHandlerProperty2(i, NArchive::NHandlerPropID::kSignatureOffset, &p); if (p.vt == VT_UI4) f.offset = p.ulVal; }
            { CPropVariant p; GetHandlerProperty2(i, NArchive::NHandlerPropID::kFlags, &p); if (p.vt == VT_UI4) f.flags = p.ulVal; }
            GetIsArc(i, &f.isArc);
            v.push_back(f);
        }
        return v;
    }();
    return list;
}

static bool IsStreamFormat(const wstring& n) {
    for (auto k : {L"gzip", L"bzip2", L"xz", L"lzma", L"lzma86", L"zstd", L"Z"}) if (n == k) return true;
    return false;
}

// ---------------------------------------------------------------- 파일 스트림
class InStreamCom Z7_final : public IInStream, public IStreamGetSize, public CMyUnknownImp {
    Z7_COM_UNKNOWN_IMP_3(ISequentialInStream, IInStream, IStreamGetSize)
    Z7_IFACE_COM7_IMP(ISequentialInStream)
    Z7_IFACE_COM7_IMP(IInStream)
    Z7_IFACE_COM7_IMP(IStreamGetSize)
public:
    IoState io;
    InFile file;
    DWORD error = 0;
    std::function<void(DWORD)> onError;
};
Z7_COM7F_IMF(InStreamCom::Read(void* data, UInt32 size, UInt32* got)) {
    DWORD n = 0, e = file.Read(data, size, &n);
    if (got) *got = n;
    if (!e) return S_OK;
    error = e;
    if (onError) onError(e);
    return e == ERROR_CANCELLED ? E_ABORT : HRESULT_FROM_WIN32(e);
}
Z7_COM7F_IMF(InStreamCom::Seek(Int64 off, UInt32 origin, UInt64* pos)) {
    u64 p = 0; DWORD e = file.Seek(off, origin, &p);
    if (pos) *pos = p;
    return HRESULT_FROM_WIN32(e);
}
Z7_COM7F_IMF(InStreamCom::GetSize(UInt64* size)) { *size = file.Size(); return S_OK; }

// ---------------------------------------------------------------- 열기
class OpenCallback Z7_final : public IArchiveOpenCallback, public IArchiveOpenVolumeCallback, public ICryptoGetTextPassword, public CMyUnknownImp {
    Z7_COM_UNKNOWN_IMP_3(IArchiveOpenCallback, IArchiveOpenVolumeCallback, ICryptoGetTextPassword)
    Z7_IFACE_COM7_IMP(IArchiveOpenCallback)
    Z7_IFACE_COM7_IMP(IArchiveOpenVolumeCallback)
    Z7_IFACE_COM7_IMP(ICryptoGetTextPassword)
public:
    wstring dir, name, password;
    Progress* progress = nullptr;
    bool asked = false;
    std::vector<wstring> missing;
    std::function<bool(wstring&)> ask;
};
Z7_COM7F_IMF(OpenCallback::SetTotal(const UInt64*, const UInt64*)) { return S_OK; }
Z7_COM7F_IMF(OpenCallback::SetCompleted(const UInt64*, const UInt64*)) { return progress->cancel ? E_ABORT : S_OK; }
Z7_COM7F_IMF(OpenCallback::GetProperty(PROPID id, PROPVARIANT* v)) {
    CPropVariant p;
    if (id == kpidName) p = name.c_str();
    else if (id == kpidIsDir) p = false;
    return p.Detach(v);
}
Z7_COM7F_IMF(OpenCallback::GetStream(const wchar_t* n, IInStream** s)) {
    *s = nullptr;
    if (progress->cancel) return E_ABORT;
    wstring full = Join(dir, NameOf(n));
    DWORD a = Attr(full);
    if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_DIRECTORY)) { missing.push_back(NameOf(n)); return S_FALSE; }
    InStreamCom* spec = new InStreamCom; CMyComPtr<IInStream> hold = spec;
    spec->io.cancel = &progress->cancel;
    if (DWORD e = spec->file.Open(spec->io, full)) return HRESULT_FROM_WIN32(e);
    *s = hold.Detach();
    return S_OK;
}
Z7_COM7F_IMF(OpenCallback::CryptoGetTextPassword(BSTR* pw)) {
    asked = true;
    if (password.empty() && !ask(password)) return E_ABORT;
    *pw = SysAllocString(password.c_str());
    return *pw ? S_OK : E_OUTOFMEMORY;
}

struct Opened {
    CMyComPtr<IInArchive> arc;
    CMyComPtr<IInArchive> outer;             // .001 묶음
    wstring format, path;                    // path: 첫 조각
    bool noPassword = false;                 // 암호를 받지 못해 열지 못함
    unsigned errorFlags = 0;
    std::vector<wstring> missing;
};

static UInt32 ArcFlags(IInArchive* a, PROPID id) {
    CPropVariant p; a->GetArchiveProperty(id, &p);
    return p.vt == VT_UI4 ? p.ulVal : p.vt == VT_UI8 ? (UInt32)p.uhVal.QuadPart : 0;
}

static HRESULT Create(const Format& f, const GUID& iid, void** out) { return CreateArchiver(&f.id, &iid, out); }

static void SetCodePage(IInArchive* a, UINT cp) {
    CMyComPtr<ISetProperties> sp;
    if (a->QueryInterface(IID_ISetProperties, (void**)&sp) != S_OK) return;
    const wchar_t* n[] = {L"cp"};
    CPropVariant v[1]; v[0] = (UInt32)cp;
    sp->SetProperties(n, v, 1);
}

// ZIP 이름에 UTF-8 표시가 없을 때, 바이트를 그대로 읽어 보고 UTF-8 인지 옛 한글(CP949)인지 정한다.
static UINT ZipCodePage(const Format& f, IInStream* s) {
    CMyComPtr<IInArchive> a;
    if (Create(f, IID_IInArchive, (void**)&a) != S_OK) return 949;
    SetCodePage(a, 28591);
    UInt64 max = 1 << 20;
    if (s->Seek(0, STREAM_SEEK_SET, nullptr) != S_OK || a->Open(s, &max, nullptr) != S_OK) return 949;
    UInt32 n = 0; a->GetNumberOfItems(&n);
    bool utf8 = true;
    for (UInt32 i = 0; i < n && utf8; i++) {
        CPropVariant p; a->GetProperty(i, kpidPath, &p);
        if (p.vt != VT_BSTR) continue;
        std::string raw; bool high = false, wide = false;
        for (const wchar_t* c = p.bstrVal; *c; c++) { if (*c > 0xFF) wide = true; if (*c >= 0x80) high = true; raw += (char)*c; }
        if (high && !wide && !LooksUtf8(raw)) utf8 = false;
    }
    a->Close();
    return utf8 ? CP_UTF8 : 949;
}

static bool OpenArchive(const wstring& given, wstring& password, Progress& prog, Ui& ui, Opened& o, wstring& error) {
    wstring path = FullPath(given);
    DWORD at = Attr(path);
    if (at == INVALID_FILE_ATTRIBUTES) { error = ErrorText(GetLastError()); return false; }
    if (at & FILE_ATTRIBUTE_DIRECTORY) { error = L"압축 파일이 아니라 폴더입니다"; return false; }
    path = FirstVolume(path);
    o.path = path;
    InStreamCom* spec = new InStreamCom; CMyComPtr<IInStream> stream = spec;
    spec->io.cancel = &prog.cancel;
    if (DWORD e = spec->file.Open(spec->io, path)) { error = L"열지 못했습니다: " + ErrorText(e); return false; }
    if (spec->file.Size() == 0) { error = L"빈 파일입니다 (0바이트)"; return false; }

    OpenCallback* cb = new OpenCallback; CMyComPtr<IArchiveOpenCallback> cbHold = cb;
    cb->dir = DirOf(path); cb->name = NameOf(path); cb->progress = &prog; cb->password = password;
    cb->ask = [&](wstring& pw) { if (ui.AskPassword(path, false, pw) && !pw.empty()) return true; o.noPassword = true; return false; };

    wstring name = NameOf(path);
    if (EndsWithI(name, L".001")) {
        for (auto& f : Formats()) if (f.name == L"Split") {
            CMyComPtr<IInArchive> sp;
            if (Create(f, IID_IInArchive, (void**)&sp) != S_OK || sp->Open(stream, nullptr, cb) != S_OK) break;
            CMyComPtr<IInArchiveGetStream> gs; CMyComPtr<ISequentialInStream> joined; CMyComPtr<IInStream> seekable;
            if (sp->QueryInterface(IID_IInArchiveGetStream, (void**)&gs) == S_OK && gs->GetStream(0, &joined) == S_OK && joined &&
                joined->QueryInterface(IID_IInStream, (void**)&seekable) == S_OK) { o.outer = sp; stream = seekable; name.resize(name.size() - 4); }
        }
        if (prog.cancel) { error = HrText(E_ABORT); return false; }
    }
    cb->missing.clear();      // 묶음 끝을 찾느라 물어본 다음 조각은 빠진 것이 아니다

    std::string head(0x9000, 0);
    { UInt64 p; stream->Seek(0, STREAM_SEEK_SET, &p); size_t n = 0;
      while (n < head.size()) { UInt32 g = 0; HRESULT hr = stream->Read(&head[n], (UInt32)(head.size() - n), &g);
        if (hr != S_OK) { error = L"읽지 못했습니다: " + HrText(hr); return false; } if (!g) break; n += g; }
      head.resize(n); }
    wstring ext = Lower(name.substr(name.find_last_of(L'.') == wstring::npos ? name.size() : name.find_last_of(L'.') + 1));
    std::vector<std::pair<const Format*, bool>> tries;      // 형식, 앞머리가 맞았는지
    for (int pass = 0; pass < 2; pass++)
        for (auto& f : Formats()) {
            if (f.name == L"Split") continue;
            bool extOk = std::find(f.exts.begin(), f.exts.end(), ext) != f.exts.end();
            bool sig = false;
            for (auto& s : f.sigs) if (head.size() >= f.offset + s.size() && head.compare(f.offset, s.size(), s) == 0) sig = true;
            if (sig && f.isArc && f.isArc((const Byte*)head.data(), head.size()) == k_IsArc_Res_NO) sig = false;
            if (pass == 0 ? sig && (!(f.flags & NArcInfoFlags::kByExtOnlyOpen) || extOk) : extOk && !sig) tries.emplace_back(&f, sig);
        }
    // ISO 와 UDF 처럼 둘 다 맞으면 확장자가 맞는 쪽, 그다음 7-Zip 등록 순서를 따른다.
    bool sigSeen = false; HRESULT last = S_FALSE;
    for (auto& t : tries) {
        const Format& f = *t.first; sigSeen |= t.second;
        UINT cp = f.name == L"zip" ? ZipCodePage(f, stream) : f.name == L"tar" ? 28591 : 0;
        for (;;) {
            CMyComPtr<IInArchive> a;
            if (Create(f, IID_IInArchive, (void**)&a) != S_OK) break;
            if (cp) SetCodePage(a, cp);
            stream->Seek(0, STREAM_SEEK_SET, nullptr);
            UInt64 max = 1 << 20; cb->asked = false; cb->missing.clear();
            HRESULT hr;
            try { hr = a->Open(stream, &max, cb); } catch (...) { hr = E_FAIL; }
            if (hr == S_OK) {
                o.arc = a; o.format = f.name; o.errorFlags = ArcFlags(a, kpidErrorFlags); o.missing = cb->missing;
                password = cb->password;
                return true;
            }
            if (prog.cancel) { error = HrText(E_ABORT); return false; }
            if (o.noPassword) { error = L"암호가 필요합니다"; return false; }
            if (cb->asked) {
                wstring pw;
                if (ui.AskPassword(path, true, pw) && !pw.empty()) { cb->password = pw; continue; }
                o.noPassword = true; error = L"암호가 맞지 않습니다"; return false;
            }
            if (spec->error) { error = L"읽지 못했습니다: " + ErrorText(spec->error); return false; }
            if (hr != S_FALSE) last = hr;
            break;
        }
    }
    if (last != S_FALSE) error = HrText(last);
    else if (sigSeen) error = L"압축 파일이 손상되어 열 수 없습니다";
    else if (ext == L"alz" || ext == L"egg") error = L"ALZ·EGG 형식은 지원하지 않습니다";
    else error = L"압축 파일이 아니거나 지원하지 않는 형식입니다";
    return false;
}

// ---------------------------------------------------------------- 항목
struct Item : Entry { bool skip = false, link = false, hasAttr = false, hasM = false, hasC = false, hasA = false; DWORD attr = 0; FILETIME ctime{}, atime{}; wstring linkTo; };

static u64 NumProp(IInArchive* a, UInt32 i, PROPID id) {
    CPropVariant p; a->GetProperty(i, id, &p);
    return p.vt == VT_UI8 ? p.uhVal.QuadPart : p.vt == VT_UI4 ? p.ulVal : 0;
}
static bool BoolProp(IInArchive* a, UInt32 i, PROPID id) { CPropVariant p; a->GetProperty(i, id, &p); return p.vt == VT_BOOL && p.boolVal != VARIANT_FALSE; }
static wstring StrProp(IInArchive* a, UInt32 i, PROPID id) { CPropVariant p; a->GetProperty(i, id, &p); return p.vt == VT_BSTR ? Str(p.bstrVal) : wstring(); }
static bool TimeProp(IInArchive* a, UInt32 i, PROPID id, FILETIME& t) {
    CPropVariant p; a->GetProperty(i, id, &p);
    if (p.vt != VT_FILETIME || (!p.filetime.dwHighDateTime && !p.filetime.dwLowDateTime)) return false;
    t = p.filetime; return true;
}

// tar 는 이름의 글자 방식을 적어 두지 않는다. 바이트 그대로(28591) 받아 이름마다 UTF-8 인지 CP949 인지 정한다.
static wstring FromRaw(const wstring& s) {
    std::string raw; bool high = false;
    for (auto c : s) { if (c == 0xF05C) c = L'_'; if (c > 0xFF) return s; high |= c >= 0x80; raw += (char)c; }
    if (!high) return s;
    UINT cp = LooksUtf8(raw) ? CP_UTF8 : 949;
    int n = MultiByteToWideChar(cp, 0, raw.c_str(), (int)raw.size(), nullptr, 0);
    wstring w(n, 0); MultiByteToWideChar(cp, 0, raw.c_str(), (int)raw.size(), &w[0], n);
    return w;
}

static Item ReadItem(IInArchive* a, UInt32 i, const wstring& fallback, bool raw) {
    Item it;
    it.path = StrProp(a, i, kpidPath);
    if (raw) it.path = FromRaw(it.path);
    if (it.path.empty()) it.path = fallback;
    it.dir = BoolProp(a, i, kpidIsDir);
    it.encrypted = BoolProp(a, i, kpidEncrypted);
    it.size = NumProp(a, i, kpidSize); it.packed = NumProp(a, i, kpidPackSize);
    it.hasM = TimeProp(a, i, kpidMTime, it.mtime); it.hasC = TimeProp(a, i, kpidCTime, it.ctime); it.hasA = TimeProp(a, i, kpidATime, it.atime);
    it.skip = BoolProp(a, i, kpidIsAltStream) || BoolProp(a, i, kpidIsAnti);
    { CPropVariant p; a->GetProperty(i, kpidAttrib, &p); if (p.vt == VT_UI4) { it.attr = p.ulVal; it.hasAttr = true; } }
    it.linkTo = StrProp(a, i, kpidSymLink);
    if (it.linkTo.empty()) it.linkTo = StrProp(a, i, kpidHardLink);
    if (raw) it.linkTo = FromRaw(it.linkTo);
    it.link = !it.linkTo.empty();
    if (it.hasAttr) {
        if ((it.attr & 0x8000) && ((it.attr >> 28) == 0xA)) it.link = true;           // 유닉스 심볼릭 링크
        if (!(it.attr & 0x8000) && (it.attr & FILE_ATTRIBUTE_REPARSE_POINT)) it.link = true;
        if (!(it.attr & 0x8000) && (it.attr & FILE_ATTRIBUTE_DIRECTORY)) it.dir = true;
    }
    return it;
}

// 압축한 이름이 안에 없을 때 쓸 이름: 보고서.txt.gz -> 보고서.txt
static wstring StreamName(const wstring& path) {
    wstring n = NameOf(path), low = Lower(n);
    size_t d = n.find_last_of(L'.');
    wstring e = d == wstring::npos ? L"" : low.substr(d + 1);
    if (e.size() > 1 && e[0] == L't' && (e == L"tgz" || e == L"tbz" || e == L"tbz2" || e == L"txz" || e == L"tzst" || e == L"taz")) return n.substr(0, d) + L".tar";
    return d == wstring::npos || d == 0 ? n + L".out" : n.substr(0, d);
}

bool ListArchive(const wstring& path, wstring& password, Progress& prog, Ui& ui, ArchiveInfo& info, wstring& error) {
    Opened o;
    if (!OpenArchive(path, password, prog, ui, o, error)) return false;
    info = ArchiveInfo(); info.format = o.format;
    UInt32 n = 0; o.arc->GetNumberOfItems(&n);
    wstring fb = StreamName(o.path);
    info.items.reserve(n);
    for (UInt32 i = 0; i < n; i++) {
        if (prog.cancel) { error = HrText(E_ABORT); return false; }
        Entry e = ReadItem(o.arc, i, fb, o.format == L"tar");
        info.encrypted |= e.encrypted;
        info.items.push_back(e);
    }
    if (IsStreamFormat(o.format) && n == 1 && IsTarStream(o.path, info.items[0].path)) info.stream = true;
    if (o.errorFlags & ~(UInt32)kpv_ErrorFlags_DataAfterEnd) error = L"압축 파일 일부가 손상되어 목록이 모자랄 수 있습니다";
    return true;
}

// ---------------------------------------------------------------- 풀기
static wstring OpText(Int32 r, bool encrypted) {
    switch (r) {
    case Op::kUnsupportedMethod: return L"지원하지 않는 압축 방식입니다";
    case Op::kDataError: return encrypted ? L"암호가 틀렸거나 내용이 손상되었습니다" : L"압축 내용이 손상되었습니다";
    case Op::kCRCError: return encrypted ? L"암호가 틀렸거나 내용이 손상되었습니다(검사값 다름)" : L"내용이 손상되었습니다(검사값 다름)";
    case Op::kUnavailable: return L"내용이 이 파일 안에 없습니다(나머지 조각이 필요합니다)";
    case Op::kUnexpectedEnd: return L"압축 파일이 중간에 끊겼습니다";
    case Op::kIsNotArc: return L"압축 파일이 아닙니다";
    case Op::kHeadersError: return L"압축 파일의 머리글이 손상되었습니다";
    case Op::kWrongPassword: return L"암호가 맞지 않습니다";
    }
    return L"풀지 못했습니다 (" + std::to_wstring(r) + L")";
}

class Extractor;
class OutStreamCom Z7_final : public ISequentialOutStream, public CMyUnknownImp {
    Z7_IFACES_IMP_UNK_1(ISequentialOutStream)
public:
    Extractor* owner; unsigned serial;
};

class Extractor Z7_final : public IArchiveExtractCallback, public ICryptoGetTextPassword, public CMyUnknownImp {
    Z7_COM_UNKNOWN_IMP_2(IArchiveExtractCallback, ICryptoGetTextPassword)
    Z7_IFACE_COM7_IMP(IProgress)
    Z7_IFACE_COM7_IMP(IArchiveExtractCallback)
    Z7_IFACE_COM7_IMP(ICryptoGetTextPassword)
public:
    IInArchive* arc = nullptr;
    Report* rep = nullptr;
    Progress* prog = nullptr;
    Ui* ui = nullptr;
    wstring dest, password, fallback;
    Conflict policy = Conflict::Ask;
    IoState io;
    bool rawNames = false;                  // tar
    bool quietProgress = false;             // tar.gz 의 안쪽: 진행률은 바깥쪽이 맡는다
    std::string zone;                       // 인터넷에서 받은 표시
    wstring fatal;
    std::vector<char> seen;                 // 항목마다 결과를 받았는지

    unsigned serial = 0;
    HRESULT WriteData(const void* data, UInt32 size, unsigned ser);
    void CloseOpenItem(const wstring& why);  // 결과를 받지 못한 채 끝난 파일 정리
    void FinishDirs();
    void VerifyNetwork();
    bool net = false;                       // 푸는 곳이 네트워크 드라이브
private:
    struct Saved { wstring name, shown; u64 size; };
    std::map<wstring, std::vector<Saved>> done_;
    struct DirTime { wstring path; FILETIME m; };
    std::vector<DirTime> dirs_;
    std::set<wstring> made_, written_;
    OutFile file_;
    bool active_ = false;
    DWORD writeError_ = 0;
    Item cur_; UInt32 curIndex_ = 0;
    wstring target_, temp_, shown_;
    DWORD EnsureDir(const wstring& d);
    void Mark(UInt32 i) { if (i < seen.size()) seen[i] = 1; }
    void Discard() { file_.CloseQuiet(); RemoveFile(temp_.empty() ? target_ : temp_); active_ = false; }
};

Z7_COM7F_IMF(OutStreamCom::Write(const void* data, UInt32 size, UInt32* done)) {
    if (done) *done = 0;
    HRESULT hr = owner->WriteData(data, size, serial);
    if (hr == S_OK && done) *done = size;
    return hr;
}
Z7_COM7F_IMF(Extractor::SetTotal(UInt64 v)) { if (!quietProgress) prog->total = v; return S_OK; }
Z7_COM7F_IMF(Extractor::SetCompleted(const UInt64* v)) { if (v && !quietProgress) prog->done = *v; return prog->cancel ? E_ABORT : S_OK; }
Z7_COM7F_IMF(Extractor::PrepareOperation(Int32)) { return S_OK; }
Z7_COM7F_IMF(Extractor::CryptoGetTextPassword(BSTR* pw)) { *pw = SysAllocString(password.c_str()); return *pw ? S_OK : E_OUTOFMEMORY; }

DWORD Extractor::EnsureDir(const wstring& d) {
    wstring k = Lower(d);
    if (made_.count(k)) return 0;
    DWORD e = MakeDirs(io, d);
    if (!e) made_.insert(k);
    return e;
}

HRESULT Extractor::WriteData(const void* data, UInt32 size, unsigned ser) {
    if (prog->cancel) return E_ABORT;
    if (!active_ || ser != serial || writeError_) return S_OK;      // 이미 실패한 파일은 나머지를 버리고 다음으로 간다
    DWORD e = file_.Write(data, size);
    if (!e) { rep->bytes += size; return S_OK; }
    if (e == ERROR_CANCELLED) return E_ABORT;
    writeError_ = e;
    if (e == ERROR_DISK_FULL || e == ERROR_HANDLE_DISK_FULL) { fatal = L"디스크 공간이 부족해 멈췄습니다"; return E_FAIL; }
    if (io.dead()) { fatal = L"저장하는 곳과 연결이 끊긴 것 같아 멈췄습니다: " + ErrorText(e); return E_FAIL; }
    return S_OK;
}

Z7_COM7F_IMF(Extractor::GetStream(UInt32 index, ISequentialOutStream** out, Int32 mode)) {
    *out = nullptr;
    CloseOpenItem(L"");
    if (prog->cancel) return E_ABORT;
    if (mode != NArchive::NExtract::NAskMode::kExtract) return S_OK;
    if (io.dead()) { fatal = L"저장하는 곳에 계속 쓸 수 없어 멈췄습니다"; return E_FAIL; }
    cur_ = ReadItem(arc, index, fallback, rawNames); curIndex_ = index;
    Mark(index);
    shown_ = cur_.path;
    prog->SetName(shown_);
    if (cur_.skip) return S_OK;
    wstring rel;
    NameResult nr = SafeRelative(cur_.path, rel);
    if (nr == NameResult::Outside) { rep->Fail(shown_, L"푸는 폴더 밖을 가리키는 이름이라 막았습니다"); return S_OK; }
    if (nr == NameResult::Empty) { if (cur_.dir) return S_OK; rel = L"이름없음"; }
    if (cur_.link) { rep->Fail(shown_, L"다른 파일을 가리키는 링크라 만들지 않았습니다" + (cur_.linkTo.empty() ? L"" : L" → " + cur_.linkTo)); return S_OK; }
    wstring full = Join(dest, rel);
    if (cur_.dir) {
        if (DWORD e = EnsureDir(full)) { if (e == ERROR_CANCELLED) return E_ABORT; rep->Fail(shown_, L"폴더를 만들지 못했습니다: " + ErrorText(e)); return S_OK; }
        rep->dirs++;
        if (cur_.hasM) dirs_.push_back({full, cur_.mtime});
        return S_OK;
    }
    if (DWORD e = EnsureDir(DirOf(full))) {
        if (e == ERROR_CANCELLED) return E_ABORT;
        rep->Fail(shown_, L"폴더를 만들지 못했습니다: " + ErrorText(e)); return S_OK;
    }
    temp_.clear();
    WIN32_FILE_ATTRIBUTE_DATA old{};
    if (GetFileAttributesExW(LongPath(full).c_str(), GetFileExInfoStandard, &old)) {
        if (written_.count(Lower(full))) {
            wstring n = UniqueName(full);
            rep->Note(shown_, L"압축 파일 안에 같은 이름이 또 있어 '" + NameOf(n) + L"'(으)로 풀었습니다");
            full = n;
        } else {
            Conflict c = policy;
            if (c == Conflict::Ask) {
                bool all = false;
                c = ui->AskConflict(full, ((u64)old.nFileSizeHigh << 32) | old.nFileSizeLow, old.ftLastWriteTime, cur_.size, cur_.mtime, all);
                if (c == Conflict::Cancel) { prog->cancel = true; return E_ABORT; }
                if (all) policy = c;
            }
            if (c == Conflict::Skip) { rep->skipped++; return S_OK; }
            if (c == Conflict::Rename) full = UniqueName(full);
            else if (old.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { rep->Fail(shown_, L"같은 이름의 폴더가 있어 파일을 만들지 못했습니다"); return S_OK; }
            else temp_ = full + L".lnz~";       // 다 풀린 뒤에 바꿔치기한다. 실패하면 원래 파일이 그대로 남는다.
        }
    }
    target_ = full;
    if (DWORD e = file_.Create(io, temp_.empty() ? target_ : temp_)) {
        if (e == ERROR_CANCELLED) return E_ABORT;
        rep->Fail(shown_, L"파일을 만들지 못했습니다: " + ErrorText(e));
        if (e == ERROR_DISK_FULL) { fatal = L"디스크 공간이 부족해 멈췄습니다"; return E_FAIL; }
        return S_OK;
    }
    active_ = true; writeError_ = 0; serial++;
    written_.insert(Lower(target_));
    OutStreamCom* s = new OutStreamCom; s->owner = this; s->serial = serial;
    CMyComPtr<ISequentialOutStream> hold = s;
    *out = hold.Detach();
    return S_OK;
}

Z7_COM7F_IMF(Extractor::SetOperationResult(Int32 r)) {
    if (!active_) return S_OK;
    if (r == Op::kDataAfterEnd) { rep->Note(shown_, L"압축 내용 뒤에 다른 자료가 더 있었습니다"); r = Op::kOK; }
    if (writeError_ || r != Op::kOK) {
        Discard();
        rep->Fail(shown_, writeError_ ? L"쓰지 못했습니다: " + ErrorText(writeError_) : OpText(r, cur_.encrypted));
        return S_OK;
    }
    if (!zone.empty()) {
        HANDLE h = CreateFileW((LongPath(file_.Path()) + L":Zone.Identifier").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(h, zone.data(), (DWORD)zone.size(), &w, nullptr); CloseHandle(h); }
    }
    DWORD e = file_.Finish(cur_.hasC ? &cur_.ctime : nullptr, cur_.hasA ? &cur_.atime : nullptr, cur_.hasM ? &cur_.mtime : nullptr, false);
    u64 size = file_.Size();
    if (!e && !temp_.empty()) e = MoveOver(io, temp_, target_);
    if (e) {
        Discard();
        if (e == ERROR_CANCELLED) return E_ABORT;
        rep->Fail(shown_, (temp_.empty() ? L"저장을 끝내지 못했습니다: " : L"있던 파일을 바꾸지 못했습니다: ") + ErrorText(e));
        return S_OK;
    }
    active_ = false;
    if (cur_.hasAttr) {
        DWORD a = cur_.attr & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
        if (cur_.attr & 0x8000) a = 0;                          // 유닉스에서 만든 속성은 옮기지 않는다
        if (a) SetFileAttributesW(LongPath(target_).c_str(), a | FILE_ATTRIBUTE_ARCHIVE);
    }
    rep->files++; prog->files++;
    if (net) done_[DirOf(target_)].push_back({NameOf(target_), shown_, size});
    return S_OK;
}

// NAS: 저장된 크기를 폴더마다 한 번씩 읽어 맞춰 본다.
void Extractor::VerifyNetwork() {
    prog->SetName(L"저장된 파일을 확인하는 중");
    for (auto& d : done_) {
        if (prog->cancel) return;
        std::map<wstring, u64> have;
        DWORD e = Fault("verify");
        if (!e) e = ListSizes(io, d.first, have);
        for (auto& f : d.second) {
            auto it = have.find(Lower(f.name));
            if (!e && it != have.end() && it->second == f.size) continue;
            rep->files--;
            rep->Fail(f.shown, e ? L"저장됐는지 확인하지 못했습니다: " + ErrorText(e) : it == have.end() ? L"저장한 파일이 보이지 않습니다" : L"저장된 크기가 원래 크기와 다릅니다");
        }
    }
}

void Extractor::CloseOpenItem(const wstring& why) {
    if (!active_) return;
    Discard();
    if (!prog->cancel) rep->Fail(shown_, writeError_ ? L"쓰지 못했습니다: " + ErrorText(writeError_) : why.empty() ? L"끝까지 풀지 못했습니다" : why);
}

void Extractor::FinishDirs() {
    for (size_t i = dirs_.size(); i-- > 0;) {
        HANDLE h = CreateFileW(LongPath(dirs_[i].path).c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h != INVALID_HANDLE_VALUE) { SetFileTime(h, nullptr, nullptr, &dirs_[i].m); CloseHandle(h); }
    }
}

// 암호가 맞는지 작은 파일 하나로 먼저 확인한다.
class TestCallback Z7_final : public IArchiveExtractCallback, public ICryptoGetTextPassword, public CMyUnknownImp {
    Z7_COM_UNKNOWN_IMP_2(IArchiveExtractCallback, ICryptoGetTextPassword)
    Z7_IFACE_COM7_IMP(IProgress)
    Z7_IFACE_COM7_IMP(IArchiveExtractCallback)
    Z7_IFACE_COM7_IMP(ICryptoGetTextPassword)
public:
    wstring password; Progress* prog = nullptr; Int32 result = Op::kOK; bool enough = false;
};
Z7_COM7F_IMF(TestCallback::SetTotal(UInt64)) { return S_OK; }
Z7_COM7F_IMF(TestCallback::SetCompleted(const UInt64* v)) { if (v && *v > (64u << 20)) enough = true; return prog->cancel || enough ? E_ABORT : S_OK; }
Z7_COM7F_IMF(TestCallback::GetStream(UInt32, ISequentialOutStream** s, Int32)) { *s = nullptr; return S_OK; }
Z7_COM7F_IMF(TestCallback::PrepareOperation(Int32)) { return S_OK; }
Z7_COM7F_IMF(TestCallback::SetOperationResult(Int32 r)) { if (r != Op::kOK) result = r; return S_OK; }
Z7_COM7F_IMF(TestCallback::CryptoGetTextPassword(BSTR* pw)) { *pw = SysAllocString(password.c_str()); return *pw ? S_OK : E_OUTOFMEMORY; }

static bool CheckPassword(Opened& o, const std::vector<Item>& items, const std::vector<char>& want, wstring& password, Progress& prog, Ui& ui, wstring& error) {
    int pick = -1;
    for (size_t i = 0; i < items.size(); i++) {
        if (!want[i] || !items[i].encrypted || items[i].dir) continue;
        if (pick < 0 || (o.format == L"zip" && items[i].size < items[pick].size && items[i].size > 0) || (items[pick].size == 0 && items[i].size)) pick = (int)i;
        if (o.format != L"zip" && items[pick].size) break;
    }
    if (pick < 0) return true;
    bool wrong = false; wstring prev;
    for (;;) {
        if (password.empty() || wrong) {
            wstring pw;
            if (!ui.AskPassword(o.path, wrong, pw) || pw.empty()) { error = wrong ? L"암호가 맞지 않습니다" : L"암호가 필요합니다"; return false; }
            if (wrong && pw == prev) { password = pw; return true; }    // 같은 암호를 또 넣으면 맞다고 보고 파일마다 결과를 알린다
            password = pw;
        }
        TestCallback* t = new TestCallback; CMyComPtr<IArchiveExtractCallback> hold = t;
        t->password = password; t->prog = &prog;
        UInt32 idx = (UInt32)pick;
        HRESULT hr;
        try { hr = o.arc->Extract(&idx, 1, 1, t); } catch (...) { hr = E_FAIL; }
        if (prog.cancel) { error = HrText(E_ABORT); return false; }
        if (t->enough || (hr == S_OK && t->result == Op::kOK)) return true;
        if (t->result == Op::kUnsupportedMethod || t->result == Op::kUnavailable || t->result == Op::kUnexpectedEnd) return true;   // 암호 문제가 아니다
        wrong = true; prev = password;
    }
}

// tar.gz: 바깥 압축을 푸는 쪽이 파이프로 넘긴다.
class PipeCallback Z7_final : public IArchiveExtractCallback, public CMyUnknownImp {
    Z7_COM_UNKNOWN_IMP_1(IArchiveExtractCallback)
    Z7_IFACE_COM7_IMP(IProgress)
    Z7_IFACE_COM7_IMP(IArchiveExtractCallback)
public:
    CMyComPtr<ISequentialOutStream> out; Progress* prog = nullptr; Int32 result = Op::kUnexpectedEnd;
};
Z7_COM7F_IMF(PipeCallback::SetTotal(UInt64 v)) { prog->total = v; return S_OK; }
Z7_COM7F_IMF(PipeCallback::SetCompleted(const UInt64* v)) { if (v) prog->done = *v; return prog->cancel ? E_ABORT : S_OK; }
Z7_COM7F_IMF(PipeCallback::GetStream(UInt32, ISequentialOutStream** s, Int32)) { CMyComPtr<ISequentialOutStream> t = out; *s = t.Detach(); return S_OK; }
Z7_COM7F_IMF(PipeCallback::PrepareOperation(Int32)) { return S_OK; }
Z7_COM7F_IMF(PipeCallback::SetOperationResult(Int32 r)) { result = r; return S_OK; }

static std::string ReadZone(const wstring& path) {
    std::string s;
    HANDLE h = CreateFileW((LongPath(path) + L":Zone.Identifier").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return s;
    char b[4096]; DWORD n = 0;
    if (ReadFile(h, b, sizeof b, &n, nullptr)) s.assign(b, n);
    CloseHandle(h);
    if (s.find("ZoneId=3") == std::string::npos && s.find("ZoneId=4") == std::string::npos) s.clear();
    return s;
}

static u64 FreeSpace(wstring dir) {
    while (!dir.empty() && Attr(dir) == INVALID_FILE_ATTRIBUTES) { wstring up = DirOf(dir); if (up == dir) break; dir = up; }
    ULARGE_INTEGER f{};
    return GetDiskFreeSpaceExW((LongPath(dir) + L"\\").c_str(), &f, nullptr, nullptr) ? f.QuadPart : ~0ull;
}

Report Extract(const ExtractOptions& opt, Progress& prog, Ui& ui) {
    Report rep;
    auto fail = [&](const wstring& m) { rep.message = m; rep.outcome = prog.cancel ? Outcome::Canceled : Outcome::Failed; return rep; };
    Opened o; wstring password = opt.password, error;
    if (!OpenArchive(opt.archive, password, prog, ui, o, error)) return fail(error);

    UInt32 n = 0; o.arc->GetNumberOfItems(&n);
    std::vector<Item> items; items.reserve(n);
    wstring fallback = StreamName(o.path);
    for (UInt32 i = 0; i < n; i++) items.push_back(ReadItem(o.arc, i, fallback, o.format == L"tar"));
    bool tarStream = IsStreamFormat(o.format) && n == 1 && IsTarStream(o.path, items[0].path);
    std::vector<char> want(n, opt.only.empty() ? 1 : 0);
    for (unsigned i : opt.only) if (i < n) want[i] = 1;
    std::vector<UInt32> idx; u64 need = 0;
    std::set<wstring> roots; bool deep = false; unsigned loose = 0;
    for (UInt32 i = 0; i < n; i++) {
        if (!want[i]) continue;
        idx.push_back(i); need += items[i].dir ? 0 : items[i].size;
        wstring rel;
        if (items[i].skip || SafeRelative(items[i].path, rel) != NameResult::Ok) continue;
        size_t s = rel.find(L'\\');
        roots.insert(Lower(rel.substr(0, s)));
        if (s != wstring::npos || items[i].dir) deep = true; else loose++;
    }
    if (idx.empty()) {
        if (o.errorFlags & ~(UInt32)kpv_ErrorFlags_DataAfterEnd) return fail(L"압축 파일이 손상되어 풀 내용이 없습니다");
        return fail(L"압축 파일 안에 아무것도 없습니다");
    }
    if (!CheckPassword(o, items, want, password, prog, ui, error)) return fail(error);

    wstring dest = FullPath(opt.dest);
    bool own = opt.folder == Folder::Always || (opt.folder == Folder::Auto && (tarStream || !(roots.size() == 1 && (deep || loose == 1))));
    if (own) dest = Join(dest, ArchiveBase(o.path));
    rep.outPath = dest;
    if (Attr(dest) == INVALID_FILE_ATTRIBUTES && !tarStream && need > FreeSpace(dest))
        return fail(L"디스크 공간이 부족합니다. 필요한 크기: " + std::to_wstring(need / 1048576 + 1) + L"MB");

    Extractor* ex = new Extractor; CMyComPtr<IArchiveExtractCallback> hold = ex;
    ex->rep = &rep; ex->prog = &prog; ex->ui = &ui; ex->dest = dest; ex->password = password; ex->fallback = fallback;
    ex->policy = opt.conflict; ex->io.cancel = &prog.cancel; ex->zone = ReadZone(o.path); ex->net = IsNetworkPath(dest);
    if (DWORD e = MakeDirs(ex->io, dest)) return fail(L"풀 폴더를 만들지 못했습니다: " + ErrorText(e));

    HRESULT hr = S_OK; Int32 outer = Op::kOK; HRESULT outerHr = S_OK;
    if (tarStream) {
        CMyComPtr<IInArchive> tar;
        for (auto& f : Formats()) if (f.name == L"tar") Create(f, IID_IInArchive, (void**)&tar);
        CMyComPtr<IArchiveOpenSeq> seq;
        tar->QueryInterface(IID_IArchiveOpenSeq, (void**)&seq);
        CStreamBinder pipe; pipe.Create_ReInit();
        CMyComPtr<ISequentialInStream> rd; CMyComPtr<ISequentialOutStream> wr;
        pipe.CreateStreams2(rd, wr);
        PipeCallback* pc = new PipeCallback; CMyComPtr<IArchiveExtractCallback> pcHold = pc;
        pc->prog = &prog; pc->out = wr; wr.Release();
        IInArchive* outerArc = o.arc;
        std::thread t([&] {
            try { outerHr = outerArc->Extract(nullptr, (UInt32)(Int32)-1, 0, pc); } catch (...) { outerHr = E_FAIL; }
            pc->out.Release();              // 쓰기 끝을 알린다
        });
        SetCodePage(tar, 28591);
        ex->arc = tar; ex->quietProgress = true; ex->rawNames = true;
        seq->OpenSeq(rd);
        try { hr = tar->Extract(nullptr, (UInt32)(Int32)-1, 0, ex); } catch (...) { hr = E_FAIL; }
        o.errorFlags |= ArcFlags(tar, kpidErrorFlags) & ~(UInt32)kpv_ErrorFlags_DataAfterEnd;
        if (hr == S_OK) {                   // tar 끝 뒤에 남은 부분까지 읽어야 바깥 검사값을 확인할 수 있다
            std::vector<char> b(1 << 16); UInt32 g = 0;
            while (rd->Read(b.data(), (UInt32)b.size(), &g) == S_OK && g) {}
        }
        tar->Close(); seq.Release(); tar.Release(); rd.Release();
        t.join();
        outer = pc->result;
    } else {
        ex->arc = o.arc; ex->rawNames = o.format == L"tar"; ex->seen.assign(n, 0);
        try { hr = o.arc->Extract(idx.data(), (UInt32)idx.size(), 0, ex); } catch (std::bad_alloc&) { hr = E_OUTOFMEMORY; } catch (...) { hr = E_FAIL; }
    }
    ex->CloseOpenItem(hr == S_OK ? L"" : hr == S_FALSE ? L"압축 내용이 손상되었습니다" : HrText(hr));
    if (ex->net) ex->VerifyNetwork();
    ex->FinishDirs();
    rep.retries = ex->io.retries;
    if (prog.cancel) { rep.outcome = Outcome::Canceled; rep.message = L"취소했습니다"; return rep; }

    if (hr != S_OK) rep.message = !ex->fatal.empty() ? ex->fatal : hr == S_FALSE ? L"압축 파일이 손상되어 중간에 멈췄습니다" : L"중간에 멈췄습니다: " + HrText(hr);
    else if (tarStream && (outerHr != S_OK || outer != Op::kOK) && outer != Op::kDataAfterEnd)
        rep.message = outerHr != S_OK && outer == Op::kOK ? HrText(outerHr) : OpText(outer, false);
    else if (o.errorFlags & ~(UInt32)kpv_ErrorFlags_DataAfterEnd)
        rep.message = o.missing.empty() ? ((o.errorFlags & kpv_ErrorFlags_UnexpectedEnd) ? L"압축 파일이 중간에 끊겨 있어 빠진 파일이 있을 수 있습니다" : L"압축 파일의 머리글이 손상되어 빠진 파일이 있을 수 있습니다")
                                        : L"나눠진 압축 파일의 조각이 없습니다: " + o.missing[0];
    if (!tarStream)
        for (UInt32 i : idx)
            if (!ex->seen[i] && !items[i].skip) rep.Fail(items[i].path, hr == S_OK ? L"풀지 못했습니다" : L"중간에 멈춰서 풀지 못했습니다");
    if (rep.files + rep.dirs + rep.skipped == 0 && (!rep.failures.empty() || !rep.message.empty())) {
        rep.outcome = Outcome::Failed;
        if (own) RemoveDirectoryW(LongPath(dest).c_str());      // 비어 있을 때만 지워진다
    } else if (!rep.failures.empty() || !rep.message.empty()) rep.outcome = Outcome::Partial;
    if (rep.message.empty() && !rep.failures.empty() && !ex->fatal.empty()) rep.message = ex->fatal;
    return rep;
}

// ---------------------------------------------------------------- 압축
struct Source { wstring arc, disk; bool dir = false; u64 size = 0; DWORD attr = 0; FILETIME m{}; };

class Updater Z7_final : public IArchiveUpdateCallback2, public ICryptoGetTextPassword2, public CMyUnknownImp {
    Z7_COM_UNKNOWN_IMP_3(IArchiveUpdateCallback, IArchiveUpdateCallback2, ICryptoGetTextPassword2)
    Z7_IFACE_COM7_IMP(IProgress)
    Z7_IFACE_COM7_IMP(IArchiveUpdateCallback)
    Z7_IFACE_COM7_IMP(IArchiveUpdateCallback2)
    Z7_IFACE_COM7_IMP(ICryptoGetTextPassword2)
public:
    std::vector<Source>* src = nullptr; Report* rep = nullptr; Progress* prog = nullptr; wstring password;
    std::mutex m; wstring readError; unsigned missed = 0;
};
Z7_COM7F_IMF(Updater::SetTotal(UInt64 v)) { prog->total = v; return S_OK; }
Z7_COM7F_IMF(Updater::SetCompleted(const UInt64* v)) { if (v) prog->done = *v; return prog->cancel ? E_ABORT : S_OK; }
Z7_COM7F_IMF(Updater::GetUpdateItemInfo(UInt32, Int32* nd, Int32* np, UInt32* ia)) { if (nd) *nd = 1; if (np) *np = 1; if (ia) *ia = (UInt32)(Int32)-1; return S_OK; }
Z7_COM7F_IMF(Updater::GetProperty(UInt32 i, PROPID id, PROPVARIANT* v)) {
    const Source& s = (*src)[i]; CPropVariant p;
    switch (id) {
    case kpidPath: p = s.arc.c_str(); break;
    case kpidIsDir: p = s.dir; break;
    case kpidSize: p = (UInt64)s.size; break;
    case kpidAttrib: p = (UInt32)s.attr; break;
    case kpidMTime: p = s.m; break;
    case kpidIsAnti: p = false; break;
    }
    return p.Detach(v);
}
Z7_COM7F_IMF(Updater::GetStream(UInt32 i, ISequentialInStream** out)) {
    *out = nullptr;
    if (prog->cancel) return E_ABORT;
    const Source& s = (*src)[i];
    prog->SetName(s.arc);
    if (s.dir) return S_OK;
    InStreamCom* f = new InStreamCom; CMyComPtr<ISequentialInStream> hold = f;
    f->io.cancel = &prog->cancel;
    if (DWORD e = f->file.Open(f->io, s.disk)) {
        if (e == ERROR_CANCELLED) return E_ABORT;
        std::lock_guard<std::mutex> l(m);
        rep->Fail(s.disk, L"읽지 못했습니다: " + ErrorText(e)); missed++;
        return S_FALSE;                     // 이 파일만 빼고 계속한다
    }
    wstring name = s.disk;
    f->onError = [this, name](DWORD e) { std::lock_guard<std::mutex> l(m); if (readError.empty() && e != ERROR_CANCELLED) readError = name + L" — " + ErrorText(e); };
    { std::lock_guard<std::mutex> l(m); rep->bytes += f->file.Size(); }
    prog->files++;
    *out = hold.Detach();
    return S_OK;
}
Z7_COM7F_IMF(Updater::SetOperationResult(Int32)) { return S_OK; }
Z7_COM7F_IMF(Updater::GetVolumeSize(UInt32, UInt64*)) { return S_FALSE; }
Z7_COM7F_IMF(Updater::GetVolumeStream(UInt32, ISequentialOutStream**)) { return E_NOTIMPL; }
Z7_COM7F_IMF(Updater::CryptoGetTextPassword2(Int32* def, BSTR* pw)) {
    *def = password.empty() ? 0 : 1;
    *pw = SysAllocString(password.c_str());
    return *pw ? S_OK : E_OUTOFMEMORY;
}

class ArcOutCom Z7_final : public IOutStream, public CMyUnknownImp {
    Z7_COM_UNKNOWN_IMP_2(ISequentialOutStream, IOutStream)
    Z7_IFACE_COM7_IMP(ISequentialOutStream)
    Z7_IFACE_COM7_IMP(IOutStream)
public:
    IoState io; OutFile file; DWORD error = 0;
    HRESULT Hr(DWORD e) { if (e) error = e; return e == ERROR_CANCELLED ? E_ABORT : HRESULT_FROM_WIN32(e); }
};
Z7_COM7F_IMF(ArcOutCom::Write(const void* d, UInt32 n, UInt32* done)) { DWORD e = file.Write(d, n); if (done) *done = e ? 0 : n; return Hr(e); }
Z7_COM7F_IMF(ArcOutCom::Seek(Int64 off, UInt32 origin, UInt64* pos)) { u64 p = 0; DWORD e = file.Seek(off, origin, &p); if (pos) *pos = p; return Hr(e); }
Z7_COM7F_IMF(ArcOutCom::SetSize(UInt64 n)) { return Hr(file.SetSize(n)); }

static void Collect(const wstring& disk, const wstring& arc, const WIN32_FIND_DATAW& fd, const std::set<wstring>& exclude, std::vector<Source>& out, Report& rep, Progress& prog) {
    if (prog.cancel) return;
    if (exclude.count(Lower(disk))) return;
    bool dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && (fd.dwReserved0 == IO_REPARSE_TAG_SYMLINK || fd.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT)) {
        if (dir) { rep.Fail(disk, L"다른 폴더를 가리키는 링크라 넣지 않았습니다"); return; }
    }
    Source s; s.arc = arc; s.disk = disk; s.dir = dir; s.m = fd.ftLastWriteTime;
    s.size = dir ? 0 : ((u64)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
    s.attr = fd.dwFileAttributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_DIRECTORY);
    if (!arc.empty()) out.push_back(s);
    if (!dir) return;
    WIN32_FIND_DATAW c; HANDLE h = INVALID_HANDLE_VALUE; IoState io; io.cancel = &prog.cancel;
    DWORD e = Retry(io, [&]() -> DWORD {
        h = FindFirstFileExW((LongPath(disk) + (disk.back() == L'\\' ? L"*" : L"\\*")).c_str(), FindExInfoBasic, &c, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (h != INVALID_HANDLE_VALUE) return 0;
        DWORD x = GetLastError();
        return x == ERROR_FILE_NOT_FOUND ? 0 : x;       // 드라이브 맨 위가 비어 있을 때
    });
    if (e) { rep.Fail(disk, L"폴더 안을 읽지 못했습니다: " + ErrorText(e)); return; }
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<WIN32_FIND_DATAW> kids;
    do { if (wcscmp(c.cFileName, L".") && wcscmp(c.cFileName, L"..")) kids.push_back(c); } while (FindNextFileW(h, &c));
    DWORD end = GetLastError();
    FindClose(h);
    if (end != ERROR_NO_MORE_FILES) rep.Fail(disk, L"폴더 목록을 끝까지 읽지 못했습니다: " + ErrorText(end));
    for (auto& k : kids) Collect(Join(disk, k.cFileName), Join(arc, k.cFileName), k, exclude, out, rep, prog);
}

bool ZipPasswordOk(const wstring& pw) {
    for (auto c : pw) if (c < 0x20 || c > 0x7E) return false;
    return pw.size() <= 99;
}

Report Compress(const CompressOptions& opt, Progress& prog, Ui& ui) {
    Report rep;
    auto fail = [&](const wstring& m) { rep.message = m; rep.outcome = prog.cancel ? Outcome::Canceled : Outcome::Failed; rep.files = 0; return rep; };
    bool zip = opt.format == L"zip";
    if (zip && !ZipPasswordOk(opt.password)) return fail(L"ZIP 암호에는 영문·숫자·기호만 쓸 수 있습니다. 한글 암호는 7Z 형식을 쓰세요");
    wstring out = FullPath(opt.output), tmp = out + L".lnz~";
    rep.outPath = out;
    DWORD oa = Attr(out);
    if (oa != INVALID_FILE_ATTRIBUTES && (oa & FILE_ATTRIBUTE_DIRECTORY)) return fail(L"같은 이름의 폴더가 있습니다");
    if (oa != INVALID_FILE_ATTRIBUTES && !opt.overwrite) return fail(L"같은 이름의 파일이 이미 있습니다");

    std::vector<Source> src; std::set<wstring> roots, exclude{Lower(out), Lower(tmp)};
    prog.SetName(L"파일 목록을 만드는 중");
    for (auto& in : opt.inputs) {
        wstring disk = FullPath(in), name = NameOf(disk);
        WIN32_FIND_DATAW fd{};
        if (disk.size() <= 3 || name.empty()) { fd.dwFileAttributes = FILE_ATTRIBUTE_DIRECTORY; name.clear(); }        // 드라이브 전체
        else {
            HANDLE h = INVALID_HANDLE_VALUE; IoState io; io.cancel = &prog.cancel;
            DWORD e = Retry(io, [&]() -> DWORD { h = FindFirstFileW(LongPath(disk).c_str(), &fd); return h == INVALID_HANDLE_VALUE ? GetLastError() : 0; });
            if (e) { rep.Fail(disk, ErrorText(e)); continue; }
            FindClose(h);
            wstring base = name;
            for (int i = 2; !roots.insert(Lower(name)).second; i++) name = base + L" (" + std::to_wstring(i) + L")";
            if (name != base) rep.Note(disk, L"이름이 겹쳐 '" + name + L"'(으)로 넣었습니다");
        }
        Collect(disk, name, fd, exclude, src, rep, prog);
    }
    if (prog.cancel) return fail(L"취소했습니다");
    if (src.empty()) return fail(rep.failures.empty() ? L"압축할 파일이 없습니다" : L"압축할 파일을 읽지 못했습니다");

    CMyComPtr<IOutArchive> arc;
    for (auto& f : Formats()) if (f.name == opt.format) Create(f, IID_IOutArchive, (void**)&arc);
    if (!arc) return fail(L"만들 수 없는 형식입니다");
    CMyComPtr<ISetProperties> sp; arc->QueryInterface(IID_ISetProperties, (void**)&sp);
    std::vector<const wchar_t*> names{L"x"}; std::vector<CPropVariant> vals; vals.emplace_back((UInt32)opt.level);
    if (zip) { names.push_back(L"cu"); vals.emplace_back(true); if (!opt.password.empty()) { names.push_back(L"em"); vals.emplace_back(L"AES256"); } }
    else if (!opt.password.empty()) { names.push_back(L"he"); vals.emplace_back(true); }
    HRESULT hr = sp->SetProperties(names.data(), vals.data(), (UInt32)names.size());
    if (hr != S_OK) return fail(L"압축 설정을 넣지 못했습니다: " + HrText(hr));

    ArcOutCom* os = new ArcOutCom; CMyComPtr<IOutStream> osHold = os;
    os->io.cancel = &prog.cancel;
    if (DWORD e = MakeDirs(os->io, DirOf(out))) return fail(L"저장할 폴더를 만들지 못했습니다: " + ErrorText(e));
    if (DWORD e = os->file.Create(os->io, tmp)) return fail(L"압축 파일을 만들지 못했습니다: " + ErrorText(e));
    Updater* up = new Updater; CMyComPtr<IArchiveUpdateCallback2> upHold = up;
    up->src = &src; up->rep = &rep; up->prog = &prog; up->password = opt.password;
    try { hr = arc->UpdateItems(os, (UInt32)src.size(), up); } catch (std::bad_alloc&) { hr = E_OUTOFMEMORY; } catch (...) { hr = E_FAIL; }
    auto drop = [&](const wstring& m) { os->file.CloseQuiet(); RemoveFile(tmp); return fail(m); };
    if (prog.cancel) return drop(L"취소했습니다");
    if (hr != S_OK) return drop(!up->readError.empty() ? L"읽는 중에 멈췄습니다: " + up->readError : os->error ? L"쓰는 중에 멈췄습니다: " + ErrorText(os->error) : HrText(hr));
    unsigned dirs = 0; for (auto& s : src) dirs += s.dir;
    rep.dirs = dirs; rep.files = (unsigned)src.size() - dirs - up->missed;
    if (rep.files + dirs == 0) return drop(L"압축할 파일을 하나도 읽지 못했습니다");
    if (DWORD e = os->file.Finish(nullptr, nullptr, nullptr, true)) return drop(L"저장을 끝내지 못했습니다: " + ErrorText(e));

    // 만든 파일을 다시 열어 항목 수를 맞춰 본 뒤에 제 이름으로 바꾼다.
    prog.SetName(L"만든 파일을 확인하는 중");
    { ArchiveInfo info; wstring pw = opt.password, err;
      if (!ListArchive(tmp, pw, prog, ui, info, err) || !err.empty()) return drop(L"만든 파일을 다시 열어 보니 이상이 있습니다: " + err);
      if (info.items.size() != rep.files + dirs) return drop(L"만든 파일의 항목 수가 맞지 않습니다"); }
    if (DWORD e = MoveOver(os->io, tmp, out)) return drop(L"압축 파일 이름을 바꾸지 못했습니다: " + ErrorText(e));
    rep.retries = os->io.retries;
    if (!rep.failures.empty()) rep.outcome = Outcome::Partial;
    return rep;
}
}
