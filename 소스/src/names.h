// 압축 파일 안의 이름을 안전한 윈도우 경로로 바꾼다.
#pragma once
#include "sys.h"
namespace ln {
enum class NameResult { Ok, Empty, Outside };     // Outside: 푸는 폴더 밖을 가리킴
NameResult SafeRelative(const wstring& raw, wstring& out);
bool IsArchiveName(const wstring& path);          // 끌어다 놓았을 때 압축 파일로 볼 확장자인가
wstring FirstVolume(const wstring& path);         // part2.rar, .002 등은 첫 조각으로
wstring ArchiveBase(const wstring& path);         // "자료.tar.gz" -> "자료"
bool IsTarStream(const wstring& path, const wstring& inner);
bool LooksUtf8(const std::string& s);
}
