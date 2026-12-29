// src/ime.hpp
// C++17 / PS4 sceImeDialog (UTF-16 ABI) with host/controller fallback OSK / PS4 + Host / SmackdLibrary target
#pragma once

#include <string>

namespace smkd {

enum class ImePollStatus {
    Running,
    Confirmed,
    Cancelled
};

bool ImeDialogBegin(const std::string& title, const std::string& initialText, int maxChars);
ImePollStatus ImeDialogPoll(std::string& outText);
bool ImeDialogIsNativeActive();

} // namespace smkd
