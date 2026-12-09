#include "vtr_string_interning.h"

#include <algorithm>
#include <iterator>
#include <ostream>
#include <stdexcept>
#include <utility>

namespace vtr {

char interned_string_iterator::operator*() const {
    if (num_parts_ == size_t(-1)) {
        throw std::out_of_range("Invalid iterator");
    }

    if (str_idx_ >= view_.size()) {
        return kSplitChar;
    } else {
        return view_.at(str_idx_);
    }
}

void interned_string_iterator::clear() {
    internment_ = nullptr;
    num_parts_ = size_t(-1);
    std::fill(parts_.begin(), parts_.end(), StringId());
    part_idx_ = size_t(-1);
    str_idx_ = size_t(-1);
    view_ = std::string_view();
}

interned_string::interned_string(std::array<StringId, kMaxParts> intern_ids, size_t n) {
    std::fill(storage_.begin(), storage_.end(), 0);
    set_num_parts(n);
    for (size_t i = 0; i < n; ++i) {
        set_id(i, intern_ids[i]);
    }
}

std::string interned_string::get(const string_internment* internment) const {
    std::string result;
    get(internment, &result);
    return result;
}

bound_interned_string interned_string::bind(const string_internment* internment) const {
    return bound_interned_string(internment, this);
}

interned_string_iterator interned_string::begin(const string_internment* internment) const {
    size_t n = num_parts();
    std::array<StringId, kMaxParts> intern_ids;

    for (size_t i = 0; i < n; ++i) {
        intern_ids[i] = id(i);
    }

    return interned_string_iterator(internment, intern_ids, n);
}

void interned_string::set_num_parts(size_t n) {
    for (size_t i = 0; i < kSizeSize; ++i) {
        storage_[i] = (n >> (i * CHAR_BIT)) & UCHAR_MAX;
    }

    if (num_parts() != n) {
        throw std::runtime_error("Storage size exceeded.");
    }
}

size_t interned_string::num_parts() const {
    size_t n = 0;
    for (size_t i = 0; i < kSizeSize; ++i) {
        n |= storage_[i] << (i * CHAR_BIT);
    }

    return n;
}

void interned_string::set_id(size_t idx, StringId id) {
    if (idx >= kMaxParts) {
        throw std::runtime_error("Storage size exceeded.");
    }

    size_t val = (size_t)id;
    for (size_t i = 0; i < kBytesPerId; ++i) {
        storage_[kSizeSize + i + idx * kBytesPerId] = (val >> (i * CHAR_BIT)) & UCHAR_MAX;
    }

    if (this->id(idx) != id) {
        throw std::runtime_error("Storage size exceeded.");
    }
}

StringId interned_string::id(size_t idx) const {
    size_t val = 0;
    for (size_t i = 0; i < kBytesPerId; ++i) {
        val |= storage_[kSizeSize + i + idx * kBytesPerId] << (i * CHAR_BIT);
    }

    return StringId(val);
}

bool operator<(bound_interned_string lhs,
               bound_interned_string rhs) noexcept {
    return std::lexicographical_compare(lhs.begin(), lhs.end(), rhs.begin(), rhs.end());
}

bool operator>=(bound_interned_string lhs,
                bound_interned_string rhs) noexcept {
    return !std::lexicographical_compare(lhs.begin(), lhs.end(), rhs.begin(), rhs.end());
}

bool operator>(bound_interned_string lhs,
               bound_interned_string rhs) noexcept {
    return rhs < lhs;
}

bool operator<=(bound_interned_string lhs,
                bound_interned_string rhs) noexcept {
    return rhs >= lhs;
}

string_internment::string_internment() = default;
string_internment::~string_internment() = default;

interned_string string_internment::intern_string(std::string_view view) {
    size_t num_parts = 1;
    for (const auto& c : view) {
        if (c == kSplitChar) {
            num_parts += 1;
        }
    }

    std::array<StringId, kMaxParts> parts;
    if (num_parts == 1 || num_parts > kMaxParts) {
        // Intern entire string.
        parts[0] = intern_one_string(view);
        return interned_string(parts, 1);
    } else {
        // Implements parts = [intern_one_string(s) for s in view.split(kSplitChar)]
        size_t idx = 0;
        size_t start = 0;

        for (size_t i = 0; i < view.size(); ++i) {
            if (view[i] == kSplitChar) {
                parts[idx++] = intern_one_string(view.substr(start, i - start));
                start = i + 1;
                if (idx == num_parts - 1) {
                    break;
                }
            }
        }

        parts[idx++] = intern_one_string(view.substr(start));
        return interned_string(parts, num_parts);
    }
}

StringId string_internment::intern_one_string(std::string_view view) {
    temporary_.assign(view.begin(), view.end());
    StringId next_id(strings_.size());
    auto result = string_to_id_.insert(std::make_pair(temporary_, next_id));
    if (result.second) {
        strings_.push_back(std::move(temporary_));
    }

    return result.first->second;
}

void interned_string::get(const string_internment* internment, std::string* output) const {
    // Implements
    // kSplitChar.join(interned_string->get_string(id(idx)) for idx in range(num_parts())));
    size_t parts = num_parts();
    size_t storage_needed = parts - 1;
    std::array<StringId, kMaxParts> intern_ids;
    for (size_t i = 0; i < parts; ++i) {
        intern_ids[i] = id(i);
        storage_needed += internment->get_string(intern_ids[i]).size();
    }

    output->clear();
    output->reserve(storage_needed);

    for (size_t i = 0; i < parts; ++i) {
        auto view = internment->get_string(intern_ids[i]);
        std::copy(view.begin(), view.end(), std::back_inserter(*output));
        if (i + 1 < parts) {
            output->push_back(kSplitChar);
        }
    }
}

interned_string_iterator::interned_string_iterator(const string_internment* internment, std::array<StringId, kMaxParts> intern_ids, size_t n)
    : internment_(internment)
    , num_parts_(n)
    , parts_(intern_ids)
    , part_idx_(0)
    , str_idx_(0) {
    if (num_parts_ == 0) {
        clear();
    } else {
        view_ = internment_->get_string(parts_[0]);
    }
}

interned_string_iterator& interned_string_iterator::operator++() {
    if (num_parts_ == size_t(-1)) {
        throw std::out_of_range("Invalid iterator");
    }

    if (str_idx_ < view_.size()) {
        // Current string has characters left, advance.
        str_idx_ += 1;
        // Normally when str_idx_ the iterator will next emit a kSplitChar,
        // but this is omitted on the last part of the string.
        if (str_idx_ == view_.size() && part_idx_ + 1 == num_parts_) {
            clear();
        }
    } else {
        // Current part of the string is out of characters, and the
        // kSplitChar has been emitted, advance to the next part.
        str_idx_ = 0;
        part_idx_ += 1;
        if (part_idx_ == num_parts_) {
            // No more parts.
            clear();
        } else {
            view_ = internment_->get_string(parts_[part_idx_]);
            if (view_.size() == 0 && part_idx_ + 1 == num_parts_) {
                // The last string part is empty, and because this is the last
                // part we don't want to emit another kSplitChar.
                clear();
            }
        }
    }

    return *this;
}

interned_string_iterator interned_string_iterator::operator++(int) {
    interned_string_iterator prev = *this;
    ++*this;

    return prev;
}

interned_string_iterator bound_interned_string::begin() const {
    return str_->begin(internment_);
}

interned_string_iterator bound_interned_string::end() const {
    return interned_string_iterator();
}

std::ostream& operator<<(std::ostream& os, bound_interned_string const& value) {
    for (const auto& c : value) {
        os << c;
    }
    return os;
}

} // namespace vtr
