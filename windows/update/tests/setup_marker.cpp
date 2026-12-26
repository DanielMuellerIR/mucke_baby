#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>

int wmain(int argc, wchar_t **argv) {
    namespace fs = std::filesystem;
    const auto root = fs::current_path();
    if (!fs::is_regular_file(root / L"mucke-update-fixture")) return 1;
    const std::wstring expectedDirectory = L"/DIR=" + root.native();
    if (argc != 8 || std::wstring_view(argv[1]) != L"/SP-"
        || std::wstring_view(argv[2]) != L"/VERYSILENT"
        || std::wstring_view(argv[3]) != L"/SUPPRESSMSGBOXES"
        || std::wstring_view(argv[4]) != L"/NORESTART"
        || std::wstring_view(argv[5]) != L"/NOCLOSEAPPLICATIONS"
        || std::wstring_view(argv[6]) != L"/NORESTARTAPPLICATIONS"
        || std::wstring_view(argv[7]) != expectedDirectory) return 2;

    if (fs::exists(root / L"mucke-setup-gated")) {
        const auto temporary = root / L"mucke-setup-armed.tmp";
        std::ofstream(temporary) << GetCurrentProcessId();
        fs::rename(temporary, root / L"mucke-setup-armed");
        for (int wait = 0; wait < 160 && !fs::exists(root / L"mucke-continue-setup"); ++wait)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (!fs::exists(root / L"mucke-continue-setup")) return 6;
    }
    std::ifstream prepared(root / L"mucke-update-fixture", std::ios::binary);
    std::ofstream state(root / L"mucke-install.state", std::ios::binary | std::ios::trunc);
    if (!prepared || !state) return 3;
    state << prepared.rdbuf();
    state.close();
    if (!state) return 4;
    std::ofstream marker(root / L"mucke-setup-started", std::ios::binary);
    marker << "fixture installer invoked\n";
    marker.close();
    return marker ? 0 : 5;
}
