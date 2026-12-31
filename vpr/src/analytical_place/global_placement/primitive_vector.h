#pragma once
/**
 * @file
 * @author  Alex Singer
 * @date    October 2024
 * @brief   The declaration of the PrimitiveVector object.
 *
 * This object is designed to store a sparse M-dimensional vector which can be
 * efficiently operated upon.
 *
 * Each dimensions of this vector is indexed using a PrimitiveVectorDim. These
 * dims are controlled outside of this class and are used to encode more complex
 * meaning based on the mass of primitives (by the Mass Calculator class).
 *
 * To keep track of the meaning of each dimension, the mass calculator also
 * has a primitive dim manager class. That class is what holds all of the
 * available dims and lookups between the models and the dims.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <vector>
#include "vtr_log.h"
#include "vtr_strong_id_range.h"

#include "primitive_vector_fwd.h"

/**
 * @brief A sparse vector class to store an M-dimensional quantity of primitives
 *        in the context of a legalizer.
 *
 * This vector is used to represent the capacity of tiles for different
 * primitives in a closed form which can be manipulated with math operations.
 *
 * This vector is also used to represent the "mass" of AP blocks in primitives,
 * since an AP block may represent many primitives.
 *
 * This vector stores floats since it is expected that, due to some heuristics,
 * the mass of a block may not be a whole number.
 *
 * This class contains useful operations to operate and compare different
 * Primitive Vectors.
 */
class PrimitiveVector {
  private:
    /// @brief Number of dimensions stored inline before spilling to the heap.
    ///
    /// Real FPGA architectures typically have 2 to 8 active primitive
    /// dimensions, so storing up to 8 floats inline avoids millions of small
    /// heap allocations during partial legalization.
    static constexpr size_t INLINE_CAPACITY = 8;

    /// @brief Logical number of stored dimensions.
    size_t size_ = 0;

    /// @brief Inline storage used when size_ <= INLINE_CAPACITY.
    std::array<float, INLINE_CAPACITY> inline_data_{};

    /// @brief Overflow storage used only when size_ > INLINE_CAPACITY.
    std::vector<float> heap_data_;

    inline float* data_ptr() {
        return (size_ <= INLINE_CAPACITY) ? inline_data_.data() : heap_data_.data();
    }

    inline const float* data_ptr() const {
        return (size_ <= INLINE_CAPACITY) ? inline_data_.data() : heap_data_.data();
    }

    inline void resize_data(size_t new_size) {
        if (new_size <= INLINE_CAPACITY) {
            if (size_ > INLINE_CAPACITY) {
                std::copy_n(heap_data_.data(), new_size, inline_data_.data());
                heap_data_.clear();
            } else if (new_size > size_) {
                std::fill(inline_data_.data() + size_, inline_data_.data() + new_size, 0.0f);
            }
        } else {
            if (size_ <= INLINE_CAPACITY) {
                heap_data_.assign(new_size, 0.0f);
                std::copy_n(inline_data_.data(), size_, heap_data_.data());
            } else {
                heap_data_.resize(new_size, 0.0f);
            }
        }
        size_ = new_size;
    }

  public:
    PrimitiveVector() = default;
    PrimitiveVector(const PrimitiveVector&) = default;
    PrimitiveVector& operator=(const PrimitiveVector&) = default;
    ~PrimitiveVector() = default;

    PrimitiveVector(PrimitiveVector&& other) noexcept
        : size_(other.size_)
        , inline_data_(other.inline_data_)
        , heap_data_(std::move(other.heap_data_)) {
        other.size_ = 0;
    }

    PrimitiveVector& operator=(PrimitiveVector&& other) noexcept {
        if (this != &other) {
            size_ = other.size_;
            inline_data_ = other.inline_data_;
            heap_data_ = std::move(other.heap_data_);
            other.size_ = 0;
        }
        return *this;
    }

    /**
     * @brief Add the value to the given dimension.
     *
     * This is a common enough feature to use its own setter.
     */
    inline void add_val_to_dim(float val, PrimitiveVectorDim dim) {
        size_t idx = (size_t)dim;
        if (idx >= size_)
            resize_data(idx + 1);
        data_ptr()[idx] += val;
    }

    /**
     * @brief Subtract the value to the given dimension.
     */
    inline void subtract_val_from_dim(float val, PrimitiveVectorDim dim) {
        size_t idx = (size_t)dim;
        if (idx >= size_)
            resize_data(idx + 1);
        data_ptr()[idx] -= val;
    }

    /**
     * @brief Get the value at the given dimension.
     */
    inline float get_dim_val(PrimitiveVectorDim dim) const {
        size_t idx = (size_t)dim;
        if (idx >= size_)
            return 0.0f;
        return data_ptr()[idx];
    }

    /**
     * @brief Set the value at the given dimension.
     */
    inline void set_dim_val(PrimitiveVectorDim dim, float val) {
        size_t idx = (size_t)dim;
        if (idx >= size_)
            resize_data(idx + 1);
        data_ptr()[idx] = val;
    }

    /// @brief Range over the dimensions stored in this vector.
    inline vtr::StrongIdRange<PrimitiveVectorDim> dims() const {
        return vtr::StrongIdRange<PrimitiveVectorDim>(PrimitiveVectorDim(0),
                                                      PrimitiveVectorDim(size_));
    }

    /**
     * @brief Equality operator between two Primitive Vectors.
     *
     * Returns true if the dimensions of each vector are equal.
     */
    inline bool operator==(const PrimitiveVector& rhs) const {
        const float* a = data_ptr();
        const float* b = rhs.data_ptr();
        const size_t min_size = std::min(size_, rhs.size_);
        for (size_t i = 0; i < min_size; i++) {
            if (a[i] != b[i])
                return false;
        }
        for (size_t i = min_size; i < size_; i++) {
            if (a[i] != 0.0f)
                return false;
        }
        for (size_t i = min_size; i < rhs.size_; i++) {
            if (b[i] != 0.0f)
                return false;
        }
        return true;
    }

    /**
     * @brief Inequality operator between two Primitive Vectors.
     */
    inline bool operator!=(const PrimitiveVector& rhs) const {
        return !operator==(rhs);
    }

    /**
     * @brief Element-wise accumulation of rhs into this.
     */
    inline PrimitiveVector& operator+=(const PrimitiveVector& rhs) {
        const size_t rhs_size = rhs.size_;
        if (rhs_size > size_) {
            resize_data(rhs_size);
        }
        float* dst = data_ptr();
        const float* src = rhs.data_ptr();
        for (size_t i = 0; i < rhs_size; i++) {
            dst[i] += src[i];
        }
        return *this;
    }

    /**
     * @brief Element-wise addition of this with rhs.
     */
    inline PrimitiveVector operator+(const PrimitiveVector& rhs) const {
        PrimitiveVector res = *this;
        res += rhs;
        return res;
    }

    /**
     * @brief Element-wise de-accumulation of rhs into this.
     */
    inline PrimitiveVector& operator-=(const PrimitiveVector& rhs) {
        const size_t rhs_size = rhs.size_;
        if (rhs_size > size_) {
            resize_data(rhs_size);
        }
        float* dst = data_ptr();
        const float* src = rhs.data_ptr();
        for (size_t i = 0; i < rhs_size; i++) {
            dst[i] -= src[i];
        }
        return *this;
    }

    /**
     * @brief Element-wise subtration of two Primitive Vectors.
     */
    inline PrimitiveVector operator-(const PrimitiveVector& rhs) const {
        PrimitiveVector res = *this;
        res -= rhs;
        return res;
    }

    /**
     * @brief Element-wise multiplication with a scalar.
     */
    inline PrimitiveVector& operator*=(float rhs) {
        float* d = data_ptr();
        for (size_t i = 0; i < size_; i++) {
            d[i] *= rhs;
        }
        return *this;
    }

    /**
     * @brief Element-wise division with a scalar.
     */
    inline PrimitiveVector& operator/=(float rhs) {
        float* d = data_ptr();
        for (size_t i = 0; i < size_; i++) {
            d[i] /= rhs;
        }
        return *this;
    }

    /**
     * @brief Element-wise division with a scalar.
     */
    inline PrimitiveVector operator/(float rhs) const {
        PrimitiveVector res = *this;
        res /= rhs;
        return res;
    }

    /**
     * @brief Returns true if any dimension of this vector is less than any
     *        dimension of rhs; false otherwise.
     */
    inline bool operator<(const PrimitiveVector& rhs) const {
        // Check for any element of this < rhs
        const float* a = data_ptr();
        const float* b = rhs.data_ptr();
        const size_t min_size = std::min(size_, rhs.size_);
        for (size_t i = 0; i < min_size; i++) {
            if (a[i] < b[i])
                return true;
        }
        for (size_t i = min_size; i < size_; i++) {
            if (a[i] < 0.0f)
                return true;
        }
        for (size_t i = min_size; i < rhs.size_; i++) {
            if (0.0f < b[i])
                return true;
        }
        return false;
    }

    /**
     * @brief Returns true if this vector has at least as much capacity as mass
     *        in every dimension where mass is non-zero.
     *
     * Equivalent to projecting a copy of this vector onto mass and checking
     * !(projected < mass), without copying or allocating.
     */
    inline bool can_fit(const PrimitiveVector& mass) const {
        const float* cap = data_ptr();
        const float* m = mass.data_ptr();
        for (size_t i = 0; i < mass.size_; i++) {
            if (m[i] != 0.0f) {
                float c = (i < size_) ? cap[i] : 0.0f;
                if (c < m[i])
                    return false;
            }
        }
        return true;
    }

    /**
     * @brief Clamps all dimension of this vector to non-negative values.
     *
     * If a dimension is negative, the dimension will become 0. If the dimension
     * is positive, it will not change.
     */
    inline void relu() {
        float* d = data_ptr();
        for (size_t i = 0; i < size_; i++) {
            if (d[i] < 0.0f)
                d[i] = 0.0f;
        }
    }

    /// @brief Subtract rhs from this vector, then clamp every dimension to be non-negative.
    /// @note Equivalent to operator-= followed by relu.
    inline void subtract_and_relu(const PrimitiveVector& rhs) {
        const size_t rhs_size = rhs.size_;
        if (rhs_size > size_) {
            resize_data(rhs_size);
        }
        float* dst = data_ptr();
        const float* src = rhs.data_ptr();
        for (size_t i = 0; i < size_; i++) {
            float r = (i < rhs_size) ? src[i] : 0.0f;
            dst[i] = std::max(0.0f, dst[i] - r);
        }
    }

    /// @brief Set this vector to lhs minus rhs with every dimension clamped to be non-negative.
    /// @note Equivalent to assigning lhs - rhs and then calling relu.
    inline void set_relu_of_difference(const PrimitiveVector& lhs, const PrimitiveVector& rhs) {
        size_t num_dims = std::max({size_, lhs.size_, rhs.size_});
        if (num_dims > size_) {
            resize_data(num_dims);
        }
        float* dst = data_ptr();
        const float* l = lhs.data_ptr();
        const float* r = rhs.data_ptr();
        const size_t l_size = lhs.size_;
        const size_t r_size = rhs.size_;
        for (size_t i = 0; i < size_; i++) {
            float lv = (i < l_size) ? l[i] : 0.0f;
            float rv = (i < r_size) ? r[i] : 0.0f;
            dst[i] = std::max(0.0f, lv - rv);
        }
    }

    /**
     * @brief Returns true if all dimensions of this vector are zero.
     */
    inline bool is_zero() const {
        const float* d = data_ptr();
        for (size_t i = 0; i < size_; i++) {
            if (d[i] != 0.f)
                return false;
        }
        return true;
    }

    /**
     * @brief Returns true if any dimension of this vector is non-zero.
     */
    inline bool is_non_zero() const {
        return !is_zero();
    }

    /**
     * @brief Returns true if all dimensions of this vector are non-negative.
     */
    inline bool is_non_negative() const {
        const float* d = data_ptr();
        for (size_t i = 0; i < size_; i++) {
            if (d[i] < 0.f)
                return false;
        }
        return true;
    }

    /**
     * @brief Computes the manhattan (L1) norm of this vector.
     *
     * This is the sum of the absolute value of all dimensions.
     */
    inline float manhattan_norm() const {
        const float* d = data_ptr();
        float mag = 0.f;
        for (size_t i = 0; i < size_; i++) {
            mag += std::abs(d[i]);
        }
        return mag;
    }

    /**
     * @brief Computes the Manhattan (L1) norm of this vector projected onto
     *        the non-zero dimensions of mask, without copying or modifying
     *        this vector.
     */
    inline float projected_manhattan_norm(const PrimitiveVector& mask) const {
        const size_t n = std::min(size_, mask.size_);
        const float* d = data_ptr();
        const float* m = mask.data_ptr();
        float mag = 0.f;
        for (size_t i = 0; i < n; i++) {
            if (m[i] != 0.0f) {
                mag += std::abs(d[i]);
            }
        }
        return mag;
    }

    /**
     * @brief Computes the sum across all dimensions of the vector.
     *
     * This is similar to manhattan_norm, however this does not take the
     * absolute value of each dimension.
     */
    inline float sum() const {
        const float* d = data_ptr();
        float total = 0.f;
        for (size_t i = 0; i < size_; i++) {
            total += d[i];
        }
        return total;
    }

    /**
     * @brief Project this vector onto the given vector.
     *
     * This basically just means zero-ing all dimension which are zero in the
     * given vector. The given vector does not need to be a unit vector.
     *
     * Example: Project <12, 32, 8, 2> onto <2, 0, 2, 0> = <12, 0, 8, 0>
     */
    inline void project(const PrimitiveVector& dir) {
        // For each dimension of this vector, if that dimension is zero in dir
        // set the dimension to zero.
        float* d = data_ptr();
        const float* dir_d = dir.data_ptr();
        const size_t dir_size = dir.size_;
        size_t last_non_zero_dim = 0;
        for (size_t i = 0; i < size_; i++) {
            if (i >= dir_size || dir_d[i] == 0.0f)
                d[i] = 0.0f;
            else
                last_non_zero_dim = i;
        }
        // Resize the vector to the last non-zero dim. This can improve performance
        // by keeping the size of vectors as small as possible.
        resize_data(last_non_zero_dim + 1);
    }

    /**
     * @brief Gets the non-zero dimensions of this vector.
     */
    inline std::vector<PrimitiveVectorDim> get_non_zero_dims() const {
        std::vector<PrimitiveVectorDim> non_zero_dims;
        const float* d = data_ptr();
        for (size_t i = 0; i < size_; i++) {
            if (d[i] != 0.0f)
                non_zero_dims.push_back((PrimitiveVectorDim)i);
        }
        return non_zero_dims;
    }

    /**
     * @brief Returns true if this and other do not share any non-zero dimensions.
     */
    inline bool are_dims_disjoint(const PrimitiveVector& other) const {
        size_t dims_to_check = std::min(size_, other.size_);
        const float* a = data_ptr();
        const float* b = other.data_ptr();
        for (size_t i = 0; i < dims_to_check; i++) {
            // If this and other both have a shared dimension, then they are not
            // perpendicular.
            if (b[i] != 0.0f && a[i] != 0.0f) {
                return false;
            }
        }
        // If they do not share any dimensions, then they are perpendicular.
        return true;
    }

    /**
     * @brief Clear the sparse vector, which is equivalent to setting it to be
     *        the zero vector.
     */
    inline void clear() {
        size_ = 0;
        heap_data_.clear();
    }

    /**
     * @brief Compute the elementwise max between two primitive vectors.
     */
    static inline PrimitiveVector max(const PrimitiveVector& lhs,
                                      const PrimitiveVector& rhs) {
        PrimitiveVector res;
        size_t num_dims = std::max(lhs.size_, rhs.size_);
        res.resize_data(num_dims);
        float* dst = res.data_ptr();
        const float* l = lhs.data_ptr();
        const float* r = rhs.data_ptr();
        for (size_t i = 0; i < num_dims; i++) {
            float lv = (i < lhs.size_) ? l[i] : 0.0f;
            float rv = (i < rhs.size_) ? r[i] : 0.0f;
            dst[i] = std::max(lv, rv);
        }
        return res;
    }

    /**
     * @brief Debug printing method.
     */
    inline void print() const {
        const float* d = data_ptr();
        for (size_t i = 0; i < size_; i++) {
            VTR_LOG("(%zu, %f)\n", i, d[i]);
        }
    }
};
