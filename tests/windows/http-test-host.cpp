#include "Host.h"
#include <windows.h>
#include <roapi.h>
#include <cstdlib>
#include <iostream>
#include <thread>
int wmain(int argc, wchar_t** argv) {
    if (argc != 3) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    RoInitialize(RO_INIT_MULTITHREADED);
    std::atomic_bool quitting = false;
    tv::HostTestOptions options;
    options.webDirOverride = argv[1];
    options.transferDirectory = argv[2];
    options.listening = [](int port) { std::cout << port << std::endl; };
    // Remote-session security fixture state comes from the environment, never from the developer's real
    // settings.json, so contract tests stay deterministic on any machine.
    options.security.confirmConnections = _wgetenv(L"TAILREMOTE_TEST_CONFIRM_CONNECTIONS") != nullptr;
    options.security.lockOnControlEnd = _wgetenv(L"TAILREMOTE_TEST_LOCK_ON_CONTROL_END") != nullptr;
    if (wchar_t* timeout = _wgetenv(L"TAILREMOTE_TEST_APPROVAL_TIMEOUT_MS")) {
        if (int parsed = _wtoi(timeout); parsed > 0) options.approvalTimeoutMs = parsed;
    }
    std::thread input([&] { std::string line; std::getline(std::cin, line); quitting = true; });
    std::string err;
    if (!tv::serve(true, quitting, nullptr, nullptr, &options, &err)) {
        std::cerr << err << std::endl;
        std::exit(1);
    }
    input.join();
    RoUninitialize();
}
