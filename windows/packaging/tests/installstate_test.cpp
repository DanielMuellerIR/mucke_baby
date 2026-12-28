#include "../installstate.h"

#include <cstdlib>
#include <iostream>

using namespace Mucke::WindowsInstall;

void require(bool success, const char *description, int line) {
    if (!success) {
        std::cerr << "installstate_test:" << line << ": " << description << '\n';
        std::exit(1);
    }
}

#define REQUIRE(condition) require(static_cast<bool>(condition), #condition, __LINE__)

InstallState reopen(const InstallState &state) {
    const auto decoded = decodeState(encodeState(state));
    REQUIRE(decoded);
    return *decoded;
}

int main() {
    InstallState state;
    REQUIRE(stage(state, "1.10.23"));
    state = reopen(state);
    REQUIRE(beginTrial(state) == "1.10.23");
    state = reopen(state);
    REQUIRE(beginTrial(state) == "1.10.23"); // Abbruch ohne bestätigte Vorversion
    REQUIRE(finishTrial(state, "1.10.23", false));
    state = reopen(state);
    REQUIRE(state.active.empty() && state.pending == "1.10.23");
    REQUIRE(!canStage(state, "1.10.23"));
    REQUIRE(canStage(state, "1.10.23-retry-1"));
    auto repaired = state;
    REQUIRE(stage(repaired, "1.10.23-retry-1"));
    repaired = reopen(repaired);
    REQUIRE(!canStage(repaired, "1.10.23-retry-2"));
    REQUIRE(beginTrial(repaired) == "1.10.23-retry-1");
    REQUIRE(finishTrial(repaired, "1.10.23-retry-1", true));
    REQUIRE(!canStage(reopen(repaired), "1.10.23-retry-2"));
    REQUIRE(beginTrial(state) == "1.10.23");
    REQUIRE(finishTrial(state, "1.10.23", true));
    state = reopen(state);
    REQUIRE(state.active == "1.10.23");

    REQUIRE(stage(state, "1.10.24"));
    state = reopen(state);
    REQUIRE(state.active == "1.10.23");
    REQUIRE(beginTrial(state) == "1.10.24");
    REQUIRE(finishTrial(state, "1.10.24", false));
    REQUIRE(state.active == "1.10.23" && state.pending.empty() && state.trial.empty());

    REQUIRE(stage(state, "1.10.24"));
    REQUIRE(beginTrial(state) == "1.10.24");
    state = reopen(state);
    REQUIRE(beginTrial(state).empty());
    REQUIRE(state.active == "1.10.23" && state.trial.empty());

    REQUIRE(stage(state, "1.10.24"));
    REQUIRE(beginTrial(state) == "1.10.24");
    REQUIRE(stage(state, "1.11.0"));
    REQUIRE(finishTrial(state, "1.10.24", true));
    state = reopen(state);
    REQUIRE(state.active == "1.10.24" && state.pending == "1.11.0");
    REQUIRE(!stage(state, "1.10.24") && !stage(state, "1.10.25"));
    REQUIRE(beginTrial(state) == "1.11.0");
    REQUIRE(finishTrial(state, "1.11.0", true));

    REQUIRE(!validVersion("1.2.3.4") && !validVersion("01.2.3") && !validVersion("1.2.65536"));
    REQUIRE(!validVersion("1.2../") && !validVersion("1.2.-1") && !validVersion("1.2."));
    REQUIRE(!decodeState("mucke-install-v1\n1.2.9\n1.2.6\n\n"));
    REQUIRE(!decodeState("mucke-install-v1\n1.2.1\n1.2.6\n1.2.9\n"));
    REQUIRE(!decodeState("mucke-install-v1\n1.2.1\n\n\ntrailing"));
    REQUIRE(directoryVersion("1.11.0-retry-9999") == "1.11.0");
    REQUIRE(directoryVersion("1.11.0-retry-0001").empty());
    REQUIRE(directoryVersion("1.11.0-retry-10000").empty());
    REQUIRE(directoryVersion("1.11.0-retry-1/..").empty());
    REQUIRE(directoryVersion("1.11.0-retry-1-retry-2").empty());
    REQUIRE(stage(state, "1.11.1-retry-1"));
    REQUIRE(!stage(state, "1.11.1-retry-2"));
    state = reopen(state);
    REQUIRE(beginTrial(state) == "1.11.1-retry-1");
    REQUIRE(!stage(state, "1.11.1-retry-2"));
    REQUIRE(!finishTrial(state, "1.11.1", true));
    REQUIRE(finishTrial(state, "1.11.1-retry-1", true));
    state = reopen(state);
    REQUIRE(state.active == "1.11.1-retry-1");
    REQUIRE(!stage(state, "1.11.1") && !stage(state, "1.11.0-retry-9999"));
    REQUIRE(!decodeState("mucke-install-v1\n1.2.3-retry-1\n1.2.3-retry-2\n\n"));
    std::cout << "A/B preparation, adoption and rollback verified\n";
}
