#pragma once
/**
 * @file
 * @brief A thin wrapper around std::regex.
 *
 * <regex> is one of the most expensive standard headers to use: each file which matches a regular expression compiles its
 * own copy of the whole regular expression engine, which takes several seconds in optimized builds. This wrapper hides
 * std::regex behind a regular (non-template) class, so that the engine is only compiled once (in vtr_regex.cpp).
 */

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace vtr {

/**
 * @brief Thrown by Regex when a pattern is invalid, or is too complex to be matched.
 */
class RegexError : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};

/**
 * @brief A compiled regular expression, using the (default) ECMAScript syntax of std::regex.
 */
class Regex {
  public:
    /// @brief Whether the case of letters is considered when matching.
    enum class e_case {
        SENSITIVE,
        INSENSITIVE
    };

    /// @brief Compiles the given pattern. Throws RegexError if it is not a valid regular expression.
    explicit Regex(const std::string& pattern, e_case case_sensitivity = e_case::SENSITIVE);

    /// @brief Returns true if the regular expression matches the entire string.
    bool match(const std::string& str) const;

    /**
     * @brief Returns true if the regular expression matches the entire string.
     *
     *  @param str
     *      The string to match.
     *  @param groups
     *      Set to the whole match (index 0) followed by each of the capture groups. Groups which did not participate in
     *      the match are empty strings. Empty if there is no match.
     */
    bool match(const std::string& str, std::vector<std::string>& groups) const;

    /// @brief Returns true if the regular expression matches any part of the string.
    bool search(const std::string& str) const;

    /// @brief Returns true if the regular expression matches any part of the string. See match() for the groups.
    bool search(const std::string& str, std::vector<std::string>& groups) const;

  private:
    struct t_impl; ///< Holds the std::regex.

    std::shared_ptr<const t_impl> impl_; ///< Immutable, hence safe to share between copies.
};

} // namespace vtr
