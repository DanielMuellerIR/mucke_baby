#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace Mucke::WindowsInstall {

struct InstallState {
    std::string active;
    std::string pending;
    std::string trial;
};

bool validVersion(std::string_view version);
bool newerVersion(std::string_view version, std::string_view other);
std::optional<InstallState> decodeState(std::string_view bytes);
std::string encodeState(const InstallState &state);
bool stage(InstallState &state, std::string_view version);
std::string beginTrial(InstallState &state);
bool finishTrial(InstallState &state, std::string_view version, bool ready);

}
