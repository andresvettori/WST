#include <filesystem>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: stexec <atari-program>\n";
        return 2;
    }

    std::cout << "stexec MVP: resolved target = "
              << std::filesystem::absolute(argv[1]).lexically_normal().string() << '\n';
    std::cout << "Worker launch is implemented in a later milestone.\n";
    return 0;
}
