#pragma once
#include "sys.h"
namespace ln {
enum class RegState { Off, On, Moved };          // Moved: 다른 위치(옛 버전)의 실행 파일로 등록됨
// root 는 보통 HKEY_CURRENT_USER. 시험에서는 따로 만든 하이브를 넣는다.
RegState MenuState(HKEY root, const wstring& exe);
DWORD SetMenu(HKEY root, const wstring& exe, bool on);
RegState AssocState(HKEY root, const wstring& exe);
DWORD SetAssoc(HKEY root, const wstring& exe, bool on);
}
