#pragma once

/**
 * @file
 * @brief  Provides basic string interning, along with pattern splitting suitable for use with FASM.
 * 
 *  For reference, string interning refers to keeping a unique copy of a string
 *  in storage, and then handing out an id to that storage location, rather than
 *  keeping the string around.  This deduplicates memory overhead for strings.
 * 
 *  This string internment has an additional feature that is splitting the
 *  input string into "parts" based on '.', which happens to be the feature
 *  separator for FASM.  This means the string "TILE.CLB.A" and "TILE.CLB.B"
 *  would be made up of the intern ids for {"TILE", "CLB", "A"} and
 *  {"TILE", "CLB", "B"} respectively, allowing some internal deduplication.
 * 
 *  Strings can contain up to kMaxParts, before they will be interned as their
 *  whole string.
 * 
 *  Interned strings (interned_string) that come from the same internment
 *  object (string_internment) can safely be checked for equality and hashed
 *  without touching the underlying string.  Lexicographical comparisons (e.g. <)
 *  requires reconstructing the string.
 * 
 *  Basic usage:
 *  -# Create a string_internment
 *  -# Invoke string_internment::intern_string, which returns the
 *     interned_string object that is the interned string's unique identifier.
 *     This identifier can be checked for equality or hashed. If
 *     string_internment::intern_string is called with the same string, a value
 *     equivalent interned_string object will be returned.
 *  -# If the original string is required, interned_string::get can be invoked
 *     to copy the string into a std::string.
 *     interned_string also provides iteration via begin/end, however the begin
 *     method requires a pointer to original string_internment object.  This is
 *     not suitable for range iteration, so the method interned_string::bind
 *     can be used to create a bound_interned_string that can be used in a
 *     range iteration context.
 * 
 *     For reference, the reason that interned_string's does not have a
 *     reference back to the string_internment object is to keep their memory
 *     footprint lower.
 */
#include <array>
#include <climits>
#include <cstdint>
#include <iosfwd>
#include <string>
#include <unordered_map>
#include <string_view>

#include "vtr_strong_id.h"
#include "vtr_vector.h"
#include "vtr_hash.h"

namespace vtr {

// Forward declare classes for pointers.
class string_internment;
class interned_string;
class interned_string_less;

// StrongId for identifying unique string pieces.
struct interned_string_tag;
typedef StrongId<interned_string_tag> StringId;

/**
 * @brief Values that control the size of the used storage
 *
 * To keep interned_string memory footprint lower and flexible, these values
 * control the size of the storage used.
 *
 * Number of bytes to represent the StringId.  This implies a maximum number of unique strings available equal to (1 << (kBytesPerId*CHAR_BIT)).
 */
constexpr size_t kBytesPerId = 3;
///@brief Maximum number of splits to accommodate before just interning the entire string.
constexpr size_t kMaxParts = 3;
///@brief Number of bytes to represent the number of splits present in an interned string.
constexpr size_t kSizeSize = 1;
///@brief Which character to split the input string by.
constexpr char kSplitChar = '.';

static_assert((1 << (CHAR_BIT * kSizeSize)) > kMaxParts, "Size of size data is too small");

/**
 * @brief Iterator over interned string.
 *
 * This object is much heavier memory wise than interned_string, so do not
 * store these.
 * 
 * This iterator only accommodates the forward_iterator concept.
 * 
 * Do no construct this iterator directly.  Use either
 * bound_interned_string::begin/end or interned_string;:begin/end.
 */
class interned_string_iterator {
  public:
    interned_string_iterator(const string_internment* internment, std::array<StringId, kMaxParts> intern_ids, size_t n);

    interned_string_iterator() {
        clear();
    }

    using value_type = char;
    using difference_type = void;
    using pointer = const char*;
    using reference = const char&;
    using iterator_category = std::forward_iterator_tag;

    char operator*() const;

    interned_string_iterator& operator++();
    interned_string_iterator operator++(int);

    friend bool operator==(const interned_string_iterator& lhs, const interned_string_iterator& rhs);

  private:
    void clear();

    const string_internment* internment_;
    size_t num_parts_;
    std::array<StringId, kMaxParts> parts_;
    size_t part_idx_;
    size_t str_idx_;
    std::string_view view_;
};

///@brief == operator
inline bool operator==(const interned_string_iterator& lhs, const interned_string_iterator& rhs) {
    return lhs.internment_ == rhs.internment_ && lhs.num_parts_ == rhs.num_parts_ && lhs.parts_ == rhs.parts_ && lhs.part_idx_ == rhs.part_idx_ && lhs.str_idx_ == rhs.str_idx_ && lhs.view_ == rhs.view_;
}

///@brief != operator
inline bool operator!=(const interned_string_iterator& lhs, const interned_string_iterator& rhs) {
    return !(lhs == rhs);
}

/**
 * @brief A interned_string bound to it's string_internment object.
 *
 * This object is heavier than just an interned_string.
 * This object holds a pointer to interned_string, so its lifetime must be
 * shorter than the parent interned_string.
 */
class bound_interned_string {
  public:
    ///@brief constructor
    bound_interned_string(const string_internment* internment, const interned_string* str)
        : internment_(internment)
        , str_(str) {}

    ///@brief return an iterator to the first part of the interned_string
    interned_string_iterator begin() const;
    ///@brief return an iterator to the last part of the interned_string
    interned_string_iterator end() const;

  private:
    const string_internment* internment_;
    const interned_string* str_;
};

/**
 * @brief Interned string value returned from a string_internment object.
 *
 * This is a value object without allocation.  It can be checked for equality
 * and hashed safely against other interned_string's generated from the same
 * string_internment.
 */
class interned_string {
  public:
    ///@brief constructor
    interned_string(std::array<StringId, kMaxParts> intern_ids, size_t n);

    /**
     * @brief Copy the underlying string into output.
     *
     * internment must the object that generated this interned_string.
     */
    void get(const string_internment* internment, std::string* output) const;

    /**
     * @brief Returns the underlying string as a std::string.
     *
     * This method will allocated memory.
     */
    std::string get(const string_internment* internment) const;

    /**
     * @brief Bind the parent string_internment and return a bound_interned_string object.
     * 
     * That bound_interned_string lifetime must be shorter than this
     * interned_string object lifetime, as bound_interned_string contains
     * a reference this object, along with a reference to the internment
     * object.
     */
    bound_interned_string bind(const string_internment* internment) const;

    ///@brief begin() function
    interned_string_iterator begin(const string_internment* internment) const;

    ///@brief end() function
    interned_string_iterator end() const {
        return interned_string_iterator();
    }

    ///@brief == operator
    friend bool operator==(interned_string lhs,
                           interned_string rhs) noexcept;
    ///@brief != operator
    friend bool operator!=(interned_string lhs,
                           interned_string rhs) noexcept;
    ///@brief hash function
    friend std::hash<interned_string>;
    friend interned_string_less;

  private:
    void set_num_parts(size_t n);

    size_t num_parts() const;

    void set_id(size_t idx, StringId id);

    StringId id(size_t idx) const;

    std::array<uint8_t, kSizeSize + kMaxParts * kBytesPerId> storage_;
};

///@brief == operator
inline bool operator==(interned_string lhs,
                       interned_string rhs) noexcept {
    return lhs.storage_ == rhs.storage_;
}

///@brief != operator
inline bool operator!=(interned_string lhs,
                       interned_string rhs) noexcept {
    return lhs.storage_ != rhs.storage_;
}

///@brief < operator
bool operator<(bound_interned_string lhs,
               bound_interned_string rhs) noexcept;

///@brief >= operator
bool operator>=(bound_interned_string lhs,
                bound_interned_string rhs) noexcept;

///@brief > operator
bool operator>(bound_interned_string lhs,
               bound_interned_string rhs) noexcept;

///@brief <= operator
bool operator<=(bound_interned_string lhs,
                bound_interned_string rhs) noexcept;

/**
 * @brief  Storage of interned string, and object capable of generating new interned_string objects.
 */
class string_internment {
  public:
    string_internment();
    ~string_internment();
    string_internment(const string_internment&) = delete;
    string_internment& operator=(const string_internment&) = delete;

    /**
     * @brief Intern a string, and return a unique identifier to that string.
     *
     * If interned_string is ever called with two strings of the same value,
     * the interned_string will be equal.
     */
    interned_string intern_string(std::string_view view);

    /**
     * @brief Retrieve a string part based on id.
     * This method should not generally be called directly.
     */
    std::string_view get_string(StringId id) const {
        return strings_[id];
    }

    ///@brief Number of unique string parts stored.
    size_t unique_strings() const {
        return strings_.size();
    }

  private:
    StringId intern_one_string(std::string_view view);

    // FIXME: This storage scheme does store 2x memory for the strings storage,
    // however it does avoid having to be concerned with what happens when
    // strings_ resizes, so for a simpler initial implementation, this is the
    // approach taken.
    vtr::vector<StringId, std::string> strings_;
    std::string temporary_;
    std::unordered_map<std::string, StringId> string_to_id_;
};

std::ostream& operator<<(std::ostream& os, bound_interned_string const& value);

/**
 * @brief A friend class to interned_string that compares 2 interned_strings
 */
class interned_string_less {
  public:
    ///@brief Return true if the first interned string is less than the second one
    bool operator()(const vtr::interned_string& lhs, const vtr::interned_string& rhs) const {
        return lhs.storage_ < rhs.storage_;
    }
};

} // namespace vtr

namespace std {
/**
 * @brief Hash function for the interned_string 
 *
 * It is defined as a friend function to interned_string class.
 * It returns a unique hash for every interned_string.
 */
template<>
struct hash<vtr::interned_string> {
    std::size_t operator()(vtr::interned_string const& s) const noexcept {
        std::size_t h = 0;
        for (const auto& data : s.storage_) {
            vtr::hash_combine(h, std::hash<char>()(data));
        }
        return h;
    }
};
} // namespace std
