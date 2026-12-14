#include "keys.h"
namespace cf {
// RegisterHotKey can accept ordinary editing and window shortcuts, silently
// taking them away from the chat composer and the annotation canvas.
static bool reserved(Binding b) {
    if (b.flags == MOD_ALT && b.vk == VK_F4)
        return true;
    if (b.flags == (MOD_CONTROL | MOD_SHIFT))
        return b.vk == 'V' || b.vk == 'Z';
    return b.flags == MOD_CONTROL && b.vk && std::string_view("ACVXYZ").find(char(b.vk)) != std::string_view::npos;
}
bool Binding::valid() const {
    if (reserved(*this))
        return false;
    if (flags & ~(MOD_CONTROL | MOD_ALT | MOD_SHIFT))
        return false;
    if (!vk)
        return flags == 0;
    if (vk >= VK_F1 && vk <= VK_F24 && vk != VK_F12)
        return true;
    return (flags & (MOD_CONTROL | MOD_ALT)) && ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'));
}
bool Binding::bind(HWND wnd, int id) const {
    return vk && valid() && RegisterHotKey(wnd, id, flags | MOD_NOREPEAT, vk);
}
wstring Binding::caption() const {
    if (!vk)
        return {};
    wstring out;
    if (flags & MOD_CONTROL)
        out += L"Ctrl+";
    if (flags & MOD_SHIFT)
        out += L"Shift+";
    if (flags & MOD_ALT)
        out += L"Alt+";
    if (vk >= VK_F1 && vk <= VK_F24)
        out += L"F" + std::to_wstring(vk - VK_F1 + 1);
    else
        out.push_back(wchar_t(vk));
    return out;
}
json shortcuts(const Bindings& b) {
    json out = json::array();
    for (auto k : b)
        out.push_back({{"mods", k.flags}, {"vk", k.vk}, {"label", utf8(k.caption())}});
    return out;
}
Bindings getBindings() {
    constexpr UINT m = MOD_CONTROL | MOD_SHIFT;
    Bindings b = {Binding{}, Binding{}, {m, VK_F8}, {m, VK_F9}, {m, VK_F10}, Binding{}};
    auto j = readJson(data() / L"shortcuts.json");
    if (j["keys"].is_array() && j["keys"].size() == b.size()) {
        for (size_t i = 0; i < b.size(); ++i)
            try {
                auto& row = j.at("keys").at(i);
                Binding k{row.at("mods").get<UINT>(), row.at("vk").get<UINT>()};
                if (k.valid())
                    b[i] = k;
            } catch (const json::exception&) {
            }
    }
    return b;
}
void updateBinding(HWND wnd, Bindings& list, int slot, Binding key) {
    if (reserved(key))
        throw std::runtime_error("保留常用编辑和关闭操作，请换个组合键");
    if (slot < 0 || slot >= int(list.size()) || !key.valid())
        throw std::runtime_error("请使用组合键或功能键，F12 除外");
    LocalGuard guard(L"Local\\CueFrame.Hotkeys.1");
    list = getBindings();
    if (list[slot] == key)
        return;
    if (key.vk) {
        for (int i = 0; i < int(list.size()); ++i)
            if (i != slot && key == list[i])
                throw std::runtime_error("这个快捷键已在 CueFrame 里使用");
        if (!key.bind(wnd, hotStart + 20))
            throw std::runtime_error("快捷键已被占用");
        UnregisterHotKey(wnd, hotStart + 20);
    }
    auto next = list;
    next[slot] = key;
    writeFile(data() / L"shortcuts.json", json{{"keys", shortcuts(next)}}.dump(2));
    list = next;
}
} // namespace cf
