# LandNoteZip

압축과 해제만 하는 가벼운 Windows 프로그램입니다. 광고, 자동 업데이트, 늘 떠 있는 프로그램이 없습니다.
실행 파일 하나(약 1.6MB)로 돌고, 설치나 .NET 같은 런타임이 필요 없습니다. Windows 10·11 64비트용이며, Windows 11에서 시험했습니다.

![풀기 화면](소스/manual/02_풀기.png)

## 내려받기

[LandNoteZip_v1.0.0.zip](https://github.com/KYJ-1/LandNoteZip/releases/download/v1.0.0/LandNoteZip_v1.0.0.zip)을 받아 풀고 `LandNoteZip_v1.0.0.exe`를 실행합니다.
전자서명이 없어 "Windows의 PC 보호" 화면이 나올 수 있습니다. [추가 정보] → [실행]을 누르면 됩니다.

## 되는 형식

| 형식 | 압축 | 풀기 |
|---|---|---|
| ZIP, 7Z (암호, 4GB 초과 포함) | ○ | ○ |
| RAR | × | ○ |
| TAR, GZ, BZ2, XZ, ZST, LZMA, CAB, ISO, LZH | × | ○ |
| 나눠진 파일(.001, .part1.rar, .z01) | × | ○ |
| ALZ, EGG | × | × |

- 옛 한글 윈도우(CP949)와 맥에서 만든 ZIP의 한글 이름을 제대로 풉니다.
- 네트워크 드라이브에서 잠깐 실패하면 다시 시도하고, 못 푼 파일은 이름과 이유를 알려 줍니다.
- 푸는 폴더 밖을 가리키는 위험한 이름은 풀지 않습니다.
- 탐색기 오른쪽 단추 메뉴와 파일 연결은 처음에 꺼져 있고, [탐색기 연결]에서 직접 켜고 끕니다.

사용법은 [사용설명서.pdf](사용설명서.pdf)에 있습니다.

## 빌드

Python만 있으면 됩니다. 컴파일러(Zig)는 pip으로 받습니다.

```powershell
python -m venv venv
venv\Scripts\python -m pip install ziglang==0.17.1
venv\Scripts\python 소스\build.py --out out
```

자동 시험은 `소스\tests\run_tests.py`에 있습니다. 일부 시험은 반디집의 `bz.exe`와 py7zr 같은 Python 패키지가 있어야 합니다.

## 라이선스

새로 쓴 부분은 GNU LGPL 2.1 이상입니다. 압축 엔진은 [7-Zip](https://www.7-zip.org) 26.06(Copyright (C) Igor Pavlov)의 소스를 고치지 않고 씁니다.
RAR을 푸는 코드에는 unRAR 제한이 있어, 이 코드로 RAR 호환 압축 프로그램을 만들 수 없습니다.
자세한 내용은 [라이선스 안내](라이선스/라이선스%20안내.txt)를 보세요.

이 프로그램은 아무런 보증 없이 제공됩니다. 7-Zip, WinRAR 개발자와 관계가 없는 프로그램입니다.

랜드노트 https://landnote.co.kr
