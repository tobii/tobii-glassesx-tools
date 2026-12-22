#include "convert_cli/run.hpp"

#include <cstddef>
#include <iostream>
#include <span>

int main(int argc, char** argv)
{
    const auto status =
        ggo::convert_cli::run(std::span<char* const>{argv, static_cast<std::size_t>(argc)}, std::cout, std::cerr);
    return static_cast<int>(status);
}
