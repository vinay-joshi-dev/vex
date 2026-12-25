#include "chronovault/filesystem/ExclusionRules.hpp"

#include <algorithm>
#include <utility>

namespace chronovault {
namespace {

std::string normalize_pattern(std::string p) {
    std::replace(p.begin(), p.end(), '\\', '/');
    while (p.size() > 2 && p[0] == '.' && p[1] == '/') {
        p.erase(0, 2);
    }
    return p;
}

}  // namespace

ExclusionRules::ExclusionRules(std::vector<std::string> patterns) {
    patterns_.reserve(patterns.size());
    for (auto& p : patterns) {
        add_pattern(std::move(p));
    }
}

void ExclusionRules::add_pattern(std::string pattern) {
    auto normalized = normalize_pattern(std::move(pattern));
    if (!normalized.empty()) {
        patterns_.push_back(std::move(normalized));
    }
}

bool ExclusionRules::match_glob(std::string_view pattern, std::string_view text) noexcept {
    std::size_t p_idx = 0;
    std::size_t t_idx = 0;
    std::size_t star_p = std::string_view::npos;
    std::size_t star_t = 0;

    while (t_idx < text.size()) {
        if (p_idx < pattern.size() && (pattern[p_idx] == '?' || pattern[p_idx] == text[t_idx])) {
            ++p_idx;
            ++t_idx;
        } else if (p_idx < pattern.size() && pattern[p_idx] == '*') {
            star_p = p_idx++;
            star_t = t_idx;
        } else if (star_p != std::string_view::npos) {
            p_idx = star_p + 1;
            t_idx = ++star_t;
        } else {
            return false;
        }
    }

    while (p_idx < pattern.size() && pattern[p_idx] == '*') {
        ++p_idx;
    }
    return p_idx == pattern.size();
}

bool ExclusionRules::is_excluded(
    std::string_view relative_posix_path,
    std::string_view filename,
    bool is_directory) const noexcept {
    if (ignore_hidden_ && !filename.empty() && filename.front() == '.') {
        return true;
    }

    for (const auto& raw_pat : patterns_) {
        std::string_view pat(raw_pat);
        const bool dir_only = !pat.empty() && pat.back() == '/';
        if (dir_only) {
            if (!is_directory) {
                // Also exclude files whose parent path already matched? Covered by pruning dir.
                // Check if any path segment matches dir_only pattern.
                pat.remove_suffix(1);
            } else {
                pat.remove_suffix(1);
            }
        }

        if (pat.find('/') != std::string_view::npos) {
            if (match_glob(pat, relative_posix_path)) {
                return true;
            }
        } else {
            if (match_glob(pat, filename)) {
                return true;
            }
        }
    }
    return false;
}

}  // namespace chronovault
