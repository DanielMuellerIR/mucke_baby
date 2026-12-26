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
        if (!value.empty() && !validVersion(value)) return std::nullopt;
        *field = value;
        bytes.remove_prefix(separator + 1);
    }
    if (!bytes.empty()
        || (!state.trial.empty() && !newerVersion(state.trial, state.active))
        || (!state.pending.empty() && (!newerVersion(state.pending, state.active)
                                       || !newerVersion(state.pending, state.trial)))) return std::nullopt;
    return state;
}

std::string encodeState(const InstallState &state) {
    return std::string(stateHeader) + state.active + '\n' + state.pending + '\n' + state.trial + '\n';
}

bool stage(InstallState &state, std::string_view version) {
    if (!newerVersion(version, state.active) || !newerVersion(version, state.pending)
        || !newerVersion(version, state.trial)) return false;
    state.pending = version;
    return true;
}

std::string beginTrial(InstallState &state) {
    // Ein vorheriger Starter ohne bestätigten Appstart darf den Versuch nicht wiederholen.
    state.trial = std::exchange(state.pending, {});
    return state.trial;
}

bool finishTrial(InstallState &state, std::string_view version, bool ready) {
    if (version.empty() || state.trial != version) return false;
    if (ready) state.active = state.trial;
    state.trial.clear();
    return true;
}

}
