#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace chronovault {

class ExclusionRules {
public:
    ExclusionRules() = default;
    explicit ExclusionRules(std::vector<std::string> patterns);

    void add_pattern(std::string pattern);
    void set_ignore_hidden(bool ignore) noexcept { ignore_hidden_ = ignore; }
    [[nodiscard]] bool ignore_hidden() const noexcept { return ignore_hidden_; }

    [[nodiscard]] const std::vector<std::string>& patterns() const noexcept { return patterns_; }

    [[nodiscard]] bool is_excluded(
        std::string_view relative_posix_path,
        std::string_view filename,
        bool is_directory) const noexcept;

    [[nodiscard]] static bool match_glob(std::string_view pattern, std::string_view text) noexcept;

private:
    std::vector<std::string> patterns_;
    bool ignore_hidden_{false};
};

}  // namespace chronovault
