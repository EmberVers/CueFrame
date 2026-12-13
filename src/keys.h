#pragma once
#include "common.h"
namespace cf {
struct Binding {
    UINT flags = 0, vk = 0;
    bool valid() const;
    bool bind(HWND wnd, int id) const;
    wstring caption() const;
    bool operator==(const Binding&) const = default;
};
using Bindings = std::array<Binding, 6>;
Bindings getBindings();
json shortcuts(const Bindings& b);
void updateBinding(HWND wnd, Bindings& values, int slot, Binding key);
inline constexpr int hotStart = 560;
} // namespace cf
