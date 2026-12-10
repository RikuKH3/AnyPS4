#pragma once

#include <functional>
#include <string>

namespace launcher {

struct SlotChoice {
    int slot = 0;
    bool withdrawn = false;
};

// useXInput / confirmButton come from the launcher settings (confirmButton: 1 = Cross/A confirms, 0 = Circle/B confirms).
SlotChoice PickSaveSlot(const std::wstring& installDirectory, int activeSlot, const std::function<bool()>& stillWanted, bool useXInput = true,
                        int confirmButton = 1);

}  // namespace launcher
