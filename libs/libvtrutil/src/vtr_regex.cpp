#include "vtr_regex.h"

#include <regex>

namespace vtr {

struct Regex::t_impl {
    std::regex regex;
};

/// @brief Runs the given function, converting the exceptions of std::regex into RegexErrors.
template<typename Fn>
static auto convert_errors(Fn&& fn) {
    try {
        return fn();
    } catch (const std::regex_error& e) {
        throw RegexError(e.what());
    }
}

/// @brief Copies the matched groups out of a std::smatch.
static std::vector<std::string> get_groups(const std::smatch& matches) {
    std::vector<std::string> groups;
    groups.reserve(matches.size());
    for (const std::ssub_match& group : matches) {
        groups.push_back(group.str());
    }
    return groups;
}

Regex::Regex(const std::string& pattern, e_case case_sensitivity) {
    std::regex::flag_type flags = std::regex::ECMAScript;
    if (case_sensitivity == e_case::INSENSITIVE) {
        flags |= std::regex::icase;
    }
    impl_ = convert_errors([&] { return std::make_shared<const t_impl>(std::regex(pattern, flags)); });
}

bool Regex::match(const std::string& str) const {
    return convert_errors([&] { return std::regex_match(str, impl_->regex); });
}

bool Regex::match(const std::string& str, std::vector<std::string>& groups) const {
    std::smatch matches;
    bool matched = convert_errors([&] { return std::regex_match(str, matches, impl_->regex); });
    groups = get_groups(matches);
    return matched;
}

bool Regex::search(const std::string& str) const {
    return convert_errors([&] { return std::regex_search(str, impl_->regex); });
}

bool Regex::search(const std::string& str, std::vector<std::string>& groups) const {
    std::smatch matches;
    bool matched = convert_errors([&] { return std::regex_search(str, matches, impl_->regex); });
    groups = get_groups(matches);
    return matched;
}

} // namespace vtr
