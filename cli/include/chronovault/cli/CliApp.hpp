#pragma once

#include <iosfwd>
#include <span>
#include <string_view>

namespace chronovault::cli {

class CliApp {
public:
    static int run(
        std::span<const std::string_view> args,
        std::ostream& out,
        std::ostream& err);
};

}  // namespace chronovault::cli
