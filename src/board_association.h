#pragma once
#include "common.h"

namespace cf::board {
// Registration is explicit. It never changes UserChoice, an existing default
// or the .pur association. Pass a private root for the isolated Windows test.
inline void registerOpenWith(HKEY classes, const fs::path& exe) {
    constexpr auto id = L"CueFrame.Board.1";
    constexpr auto failed = "无法添加到打开方式，请检查当前用户权限";
    const auto checkKey = [&](LSTATUS status) {
        if (status != ERROR_SUCCESS)
            throw std::runtime_error(failed);
    };
    auto write = [&](const wchar_t* key, const wstring& value) {
        checkKey(RegSetKeyValueW(classes, key, nullptr, REG_SZ, value.c_str(),
                                 DWORD((value.size() + 1) * sizeof(wchar_t))));
    };
    if (!exe.is_absolute() || !fs::is_regular_file(exe) || exe.native().find_first_of(L"\"%") != wstring::npos)
        throw std::runtime_error(failed);
    const auto quoted = L"\"" + exe.native() + L"\"";
    write(id, L"CueFrame 参考画板");
    write(L"CueFrame.Board.1\\DefaultIcon", quoted + L",0");
    write(L"CueFrame.Board.1\\shell\\open\\command", quoted + L" --board \"%1\"");
    checkKey(RegSetKeyValueW(classes, L".frameref\\OpenWithProgids", id, REG_NONE, nullptr, 0));
}
#ifndef CUEFRAME_CHECKS
inline void offerAssociation() {
    HKEY classes{};
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes", 0, KEY_CREATE_SUB_KEY | KEY_SET_VALUE, &classes) !=
        ERROR_SUCCESS)
        throw std::runtime_error("无法访问当前用户的文件关联");
    struct Close {
        HKEY key;
        ~Close() { RegCloseKey(key); }
    } close{classes};
    registerOpenWith(classes, executable());
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}
#endif
} // namespace cf::board
