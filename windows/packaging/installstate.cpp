#include "installstate.h"

#include <array>
#include <charconv>
#include <utility>

namespace Mucke::WindowsInstall {
namespace {

using Version = std::array<unsigned, 3>;
constexpr std::string_view stateHeader = "mucke-install-v1\n";

std::optional<Version> parseVersion(std::string_view text) {
    Version version{};
    for (size_t i = 0; i < version.size(); ++i) {
        const auto dot = text.find('.');
        if ((dot != text.npos) != (i + 1 < version.size())) return std::nullopt;
        const auto field = text.substr(0, dot);
        if (field.empty() || (field.size() > 1 && field.front() == '0')) return std::nullopt;
        const auto end = field.data() + field.size();
        const auto value = std::from_chars(field.data(), end, version[i]);
        if (value.ec != std::errc{} || value.ptr != end || version[i] > 65535) return std::nullopt;
        if (dot != text.npos) text.remove_prefix(dot + 1);
    }
    return version;
}

}

bool validVersion(std::string_view version) {
    return parseVersion(version).has_value();
}

std::string_view directoryVersion(std::string_view directory) {
    constexpr std::string_view suffix = "-retry-";
    const auto marker = directory.find(suffix);
    const auto version = directory.substr(0, marker);
    if (!validVersion(version)) return {};
    if (marker == directory.npos) return version;
    const auto serial = directory.substr(marker + suffix.size());
    if (serial.empty() || serial.front() == '0') return {};
    unsigned attempt = 0;
    const auto end = serial.data() + serial.size();
    const auto value = std::from_chars(serial.data(), end, attempt);
    if (value.ec != std::errc{} || value.ptr != end || attempt > 9999) return {};
    return version;
}

bool newerVersion(std::string_view version, std::string_view other) {
    const auto candidate = parseVersion(version);
    if (!candidate) return false;
    if (other.empty()) return true;
    const auto baseline = parseVersion(other);
    return baseline && *candidate > *baseline;
}

std::optional<InstallState> decodeState(std::string_view bytes) {
    if (bytes.substr(0, stateHeader.size()) != stateHeader) return std::nullopt;
    bytes.remove_prefix(stateHeader.size());
    InstallState state;
    for (auto *field : {&state.active, &state.pending, &state.trial}) {
        const auto separator = bytes.find('\n');
        if (separator == bytes.npos) return std::nullopt;
        const auto value = bytes.substr(0, separator);
        if (!value.empty() && directoryVersion(value).empty()) return std::nullopt;
        *field = value;
        bytes.remove_prefix(separator + 1);
    }
    // Zustände ohne fehlgeschlagenen Erststart bleiben auch für ältere Starter lesbar.
    if (bytes == "first-trial-failed\n" && state.active.empty() && state.trial.empty() && !state.pending.empty()) {
        state.firstTrialFailed = true;
        bytes = {};
    }
    if (!bytes.empty()
        || (!state.trial.empty() && !newerVersion(directoryVersion(state.trial), directoryVersion(state.active)))
        || (!state.pending.empty() && !canStage({state.active, {}, state.trial}, state.pending))) return std::nullopt;
    return state;
}

std::string encodeState(const InstallState &state) {
    return std::string(stateHeader) + state.active + '\n' + state.pending + '\n' + state.trial + '\n'
        + (state.firstTrialFailed ? "first-trial-failed\n" : "");
}

bool canStage(const InstallState &state, std::string_view directory) {
    const auto version = directoryVersion(directory);
    if (version.empty()) return false;
    for (const auto *reference : {&state.active, &state.pending, &state.trial}) {
        if (reference->empty()) continue;
        if (reference == &state.pending && state.firstTrialFailed
            && version == directoryVersion(*reference) && directory != *reference) continue;
        const auto installed = directoryVersion(*reference);
        if (installed.empty() || !newerVersion(version, installed)) return false;
    }
    return true;
}

bool stage(InstallState &state, std::string_view directory) {
    if (!canStage(state, directory)) return false;
    state.pending = directory;
    state.firstTrialFailed = false;
    return true;
}

std::string beginTrial(InstallState &state) {
    // Nach einem abgebrochenen Erststart existiert noch kein Rückfallziel.
    if (state.active.empty() && state.pending.empty()) return state.trial;
    state.firstTrialFailed = false;
    state.trial = std::exchange(state.pending, {});
    return state.trial;
}

bool finishTrial(InstallState &state, std::string_view version, bool ready) {
    if (version.empty() || state.trial != version) return false;
    if (ready) state.active = state.trial;
    else if (state.active.empty() && state.pending.empty()) {
        state.pending = state.trial;
        state.firstTrialFailed = true;
    }
    state.trial.clear();
    return true;
}

}
