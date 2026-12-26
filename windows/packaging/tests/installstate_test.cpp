#include "../installstate.h"

#include <cassert>
#include <iostream>

using namespace Mucke::WindowsInstall;

InstallState reopen(const InstallState &state) {
    const auto decoded = decodeState(encodeState(state));
    assert(decoded);
    return *decoded;
}

int main() {
    InstallState state;
    assert(stage(state, "1.10.23"));
    state = reopen(state);
    assert(beginTrial(state) == "1.10.23");
    assert(finishTrial(state, "1.10.23", true));
    state = reopen(state);
    assert(state.active == "1.10.23");

    assert(stage(state, "1.10.24"));
    state = reopen(state);
    assert(state.active == "1.10.23");
    assert(beginTrial(state) == "1.10.24");
    assert(finishTrial(state, "1.10.24", false));
    assert(state.active == "1.10.23" && state.pending.empty() && state.trial.empty());

    assert(stage(state, "1.10.24"));
    assert(beginTrial(state) == "1.10.24");
    state = reopen(state);
    assert(beginTrial(state).empty());
    assert(state.active == "1.10.23" && state.trial.empty());

    assert(stage(state, "1.10.24"));
    assert(beginTrial(state) == "1.10.24");
    assert(stage(state, "1.11.0"));
    assert(finishTrial(state, "1.10.24", true));
    state = reopen(state);
    assert(state.active == "1.10.24" && state.pending == "1.11.0");
    assert(!stage(state, "1.10.24") && !stage(state, "1.10.25"));
    assert(beginTrial(state) == "1.11.0");
    assert(finishTrial(state, "1.11.0", true));

    assert(!validVersion("1.2.3.4") && !validVersion("01.2.3") && !validVersion("1.2.65536"));
    assert(!validVersion("1.2../") && !validVersion("1.2.-1") && !validVersion("1.2."));
    assert(!decodeState("mucke-install-v1\n1.2.9\n1.2.6\n\n"));
    assert(!decodeState("mucke-install-v1\n1.2.1\n1.2.6\n1.2.9\n"));
    assert(!decodeState("mucke-install-v1\n1.2.1\n\n\ntrailing"));
    std::cout << "A/B preparation, adoption and rollback verified\n";
}
