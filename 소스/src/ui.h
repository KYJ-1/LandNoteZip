#pragma once
#include "engine.h"
namespace ln {
struct Start {
    enum Kind { Open, Here, NewFolder, Add } kind = Open;
    std::vector<wstring> paths;
};
int RunWindow(HINSTANCE inst, const Start& start);
wstring ExePath();
wstring SizeText(u64 n);
wstring Summary(const Report& r, bool extract);
}
