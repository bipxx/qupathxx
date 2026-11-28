#include "omero_cli.hpp"
#include <csignal>
#include <cstdio>
#include <iostream>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace {
std::atomic<bool> cancelled{false};
void stop(int) {
    cancelled.store(true);
}
} // namespace

int main(int argc, char** argv) {
    std::signal(SIGINT, stop);
    std::signal(SIGTERM, stop);
    try {
#ifdef _WIN32
        const bool interactive = _isatty(_fileno(stdin)) != 0;
#else
        const bool interactive = isatty(STDIN_FILENO) != 0;
#endif
        return qpx::detail::omero_cli({argv + 1, argv + argc}, cancelled, {},
                                      interactive ? nullptr : &std::cin);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
}
