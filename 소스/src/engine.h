// 압축·해제 엔진부. 실제 압축 계산은 7-Zip 소스가 한다.
#pragma once
#include "sys.h"
#include <memory>
#include <mutex>

namespace ln {

struct Progress {                       // 작업 스레드가 쓰고 화면이 읽는다
    std::atomic<u64> total{0}, done{0};
    std::atomic<unsigned> files{0};
    std::atomic<bool> cancel{false};
    void SetName(const wstring& n) { std::lock_guard<std::mutex> l(m_); name_ = n; }
    wstring Name() { std::lock_guard<std::mutex> l(m_); return name_; }
    void Reset() { total = 0; done = 0; files = 0; cancel = false; SetName(L""); }
private:
    std::mutex m_;
    wstring name_;
};

enum class Conflict { Ask, Overwrite, Skip, Rename, Cancel };

struct Ui {                             // 작업 중에 사람에게 물어볼 때
    virtual ~Ui() {}
    // 암호를 받는다. wrong: 앞서 넣은 암호가 틀림. false 면 그만둔다.
    virtual bool AskPassword(const wstring& archive, bool wrong, wstring& pw) = 0;
    virtual Conflict AskConflict(const wstring& path, u64 oldSize, const FILETIME& oldTime, u64 newSize, const FILETIME& newTime, bool& forAll) = 0;
};

enum class Outcome { Ok, Partial, Failed, Canceled };

struct Report {
    Outcome outcome = Outcome::Ok;
    unsigned files = 0, dirs = 0, skipped = 0, retries = 0;
    u64 bytes = 0;
    std::vector<std::pair<wstring, wstring>> failures;   // 이름, 이유
    std::vector<std::pair<wstring, wstring>> notices;    // 했지만 알려야 할 것
    wstring message;                                     // 전체에 걸친 이유
    wstring outPath;                                     // 푼 폴더 또는 만든 파일
    void Fail(const wstring& n, const wstring& why) { failures.emplace_back(n, why); }
    void Note(const wstring& n, const wstring& why) { notices.emplace_back(n, why); }
};

struct Entry { wstring path; bool dir = false, encrypted = false; u64 size = 0, packed = 0; FILETIME mtime{}; };

struct ArchiveInfo {
    wstring format;
    std::vector<Entry> items;
    bool stream = false;        // tar.gz 처럼 풀어 봐야 목록을 아는 형식
    bool encrypted = false;
};

enum class Folder { None, Auto, Always };

struct ExtractOptions {
    wstring archive, dest;
    Folder folder = Folder::Auto;
    Conflict conflict = Conflict::Ask;
    wstring password;                       // 비어 있으면 필요할 때 묻는다
    std::vector<unsigned> only;             // 비어 있으면 전부. ArchiveInfo::items 의 순번
};

struct CompressOptions {
    std::vector<wstring> inputs;
    wstring output;
    wstring format = L"zip";                // zip 또는 7z
    int level = 5;                          // 0 묶기만, 1 빠르게, 5 보통, 9 최대
    wstring password;
    bool overwrite = false;
};

// 성공이면 true. 실패하면 error 에 이유.
bool ListArchive(const wstring& path, wstring& password, Progress& p, Ui& ui, ArchiveInfo& info, wstring& error);
Report Extract(const ExtractOptions& o, Progress& p, Ui& ui);
Report Compress(const CompressOptions& o, Progress& p, Ui& ui);
bool ZipPasswordOk(const wstring& pw);      // ZIP 암호는 영문·숫자·기호만
}
