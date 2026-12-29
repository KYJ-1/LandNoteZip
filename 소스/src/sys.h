// 파일·폴더 다루기. NAS 처럼 잠깐 실패할 수 있는 곳을 생각해 모든 쓰기는 다시 시도한다.
#pragma once
#include <windows.h>
#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace ln {
using std::wstring;
typedef unsigned long long u64;

// 이어지는 실패를 세어, 저장 장치가 아예 끊겼을 때 파일마다 몇 초씩 기다리지 않게 한다.
struct IoState {
    std::atomic<bool>* cancel = nullptr;
    int failStreak = 0;       // 연달아 끝내 실패한 횟수
    unsigned retries = 0;     // 다시 시도해서 성공한 횟수
    bool canceled() const { return cancel && cancel->load(); }
    bool dead() const { return failStreak >= 10; }
};

bool IsTransient(DWORD e);
bool IsNetworkError(DWORD e);
// op 는 성공하면 0, 실패하면 GetLastError 값을 돌려준다.
DWORD Retry(IoState& io, const std::function<DWORD()>& op);

wstring LongPath(const wstring& full);          // \\?\ 접두어
wstring FullPath(const wstring& path);
wstring DirOf(const wstring& path);
wstring NameOf(const wstring& path);
wstring Join(const wstring& dir, const wstring& name);
wstring Lower(wstring s);
bool EndsWithI(const wstring& s, const wchar_t* tail);
bool IsNetworkPath(const wstring& full);

DWORD Attr(const wstring& full);                // 없으면 INVALID_FILE_ATTRIBUTES
DWORD MakeDirs(IoState& io, const wstring& full);
DWORD RemoveFile(const wstring& full);
DWORD MoveOver(IoState& io, const wstring& from, const wstring& to);
wstring UniqueName(const wstring& full);        // "이름 (2).확장자"
wstring ErrorText(DWORD e);                     // 한국어 설명 + 번호

// 다시 열기와 이어 쓰기를 하는 파일
class OutFile {
public:
    ~OutFile() { CloseQuiet(); }
    DWORD Create(IoState& io, const wstring& full);
    DWORD Write(const void* data, size_t size);
    DWORD Seek(long long off, DWORD origin, u64* pos);
    DWORD SetSize(u64 size);
    // 시각을 넣고 크기를 확인한 뒤 닫는다. 네트워크에서 flush 거나 큰 파일이면 서버까지 내려쓴 것도 확인한다.
    DWORD Finish(const FILETIME* c, const FILETIME* a, const FILETIME* m, bool flush);
    void CloseQuiet();
    bool IsOpen() const { return h_ != INVALID_HANDLE_VALUE; }
    const wstring& Path() const { return path_; }
    u64 Size() const { return size_; }
private:
    DWORD Reopen();
    HANDLE h_ = INVALID_HANDLE_VALUE;
    wstring path_;
    IoState* io_ = nullptr;
    u64 pos_ = 0, size_ = 0;
    bool net_ = false;
};

// 폴더 하나의 파일 크기를 한 번에 읽는다. 이름은 소문자.
DWORD ListSizes(IoState& io, const wstring& dir, std::map<wstring, u64>& out);

class InFile {
public:
    ~InFile() { Close(); }
    DWORD Open(IoState& io, const wstring& full);
    DWORD Read(void* data, DWORD size, DWORD* got);
    DWORD Seek(long long off, DWORD origin, u64* pos);
    u64 Size() const { return size_; }
    u64 Pos() const { return pos_; }
    void Close();
private:
    DWORD OpenOnce();
    HANDLE h_ = INVALID_HANDLE_VALUE;
    wstring path_;
    IoState* io_ = nullptr;
    u64 pos_ = 0, size_ = 0;
    FILETIME mtime_{};
};

#ifdef LNZ_TEST
// 시험용: 환경변수 LNZ_FAULT="create:3:2,write:64:1,mkdir:3:9999" (동작:오류번호:횟수)
DWORD Fault(const char* op);
#else
inline DWORD Fault(const char*) { return 0; }
#endif
}
