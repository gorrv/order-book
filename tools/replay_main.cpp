#include <fstream>
#include <iostream>

#include "lob/replay.hpp"

// Usage: ob_replay commands.txt     (or pipe the commands in on standard input)
int main(int argc, char** argv) {
    if (argc > 2) {
        std::cerr << "usage: ob_replay [commands-file]\n";
        return 2;
    }
    if (argc == 2) {
        std::ifstream file(argv[1]);
        if (!file) {
            std::cerr << "cannot open " << argv[1] << '\n';
            return 1;
        }
        lob::replay(file, std::cout);
    } else {
        lob::replay(std::cin, std::cout);
    }
    return 0;
}
