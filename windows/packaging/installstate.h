#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace Mucke::WindowsInstall {

struct InstallState {
    // Jede Referenz ist der exakte Ordnername unter versions/.
    std::string active;
    std::string pending;
    std::string trial;
    bool firstTrialFailed = false;
};

bool validVersion(std::string_view version);
std::string_view directoryVersion(std::string_view directory);
bool newerVersion(std::string_view version, std::string_view other);
std::optional<InstallState> decodeState(std::string_view bytes);
std::string encodeState(const InstallState &state);
bool canStage(const InstallState &state, std::string_view directory);
bool stage(InstallState &state, std::string_view directory);
std::string beginTrial(InstallState &state);
bool finishTrial(InstallState &state, std::string_view version, bool ready);

}
