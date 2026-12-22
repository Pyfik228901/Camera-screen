#include "App.h"
#include <string>
#include <vector>

namespace {

int RunWithArgs(const std::vector<std::string>& args) {
    camscreen::LaunchOptions opts{};
    for (const auto& arg : args) {
        if (arg == "--self-test") {
            opts.selfTest = true;
        } else if (arg.rfind("--test-out=", 0) == 0) {
            std::string p = arg.substr(11);
            opts.testOutputDir = std::filesystem::path(std::u8string(
                reinterpret_cast<const char8_t*>(p.data()),
                reinterpret_cast<const char8_t*>(p.data() + p.size())));
        }
    }
    camscreen::Application app;
    return app.Run(opts);
}

} // namespace

#ifdef _WIN32
#include "platform/windows/WinCompat.h"
#include <shellapi.h>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR lpCmdLine, int) {
    std::vector<std::string> args;
    if (lpCmdLine && lpCmdLine[0] != L'\0') {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(lpCmdLine, &argc);
        if (argv) {
            for (int i = 0; i < argc; ++i) {
                args.push_back(camscreen::WideToUtf8(argv[i]));
            }
            LocalFree(argv);
        }
    }
    return RunWithArgs(args);
}
#else
int main(int argc, char** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        args.emplace_back(argv[i]);
    }
    return RunWithArgs(args);
}
#endif
