#pragma once

#include <string>
#include <string_view>

namespace Mucke::WindowsInstall {

inline std::wstring quoteArgument(std::wstring_view argument) {
    // CreateProcess übernimmt einen String, MSVC zerlegt ihn nach den Backslash-Regeln.
    std::wstring quoted = L"\"";
    size_t backslashes = 0;
    for (const wchar_t character : argument) {
        if (character == L'\\') {
            ++backslashes;
            continue;
        }
        quoted.append(character == L'"' ? 2 * backslashes + 1 : backslashes, L'\\');
        quoted.push_back(character);
        backslashes = 0;
    }
    quoted.append(2 * backslashes, L'\\');
    quoted.push_back(L'"');
    return quoted;
}

}
