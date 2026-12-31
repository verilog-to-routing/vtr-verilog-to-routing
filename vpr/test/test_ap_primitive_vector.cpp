/**
 * @file
 * @author  Alex Singer
 * @date    October 2024
 * @brief   Unit tests for the PrimitiveVector object
 *
 * Very quick functionality checks to make sure that the methods inside of the
 * PrimitiveVector object are working as expected.
 */

#include <algorithm>
#include "catch2/catch_test_macros.hpp"
#include "primitive_vector.h"

namespace {

TEST_CASE("test_ap_primitive_vector_verify", "[vpr_ap]") {
    PrimitiveVectorDim dim_0 = static_cast<PrimitiveVectorDim>(0);
    PrimitiveVectorDim dim_1 = static_cast<PrimitiveVectorDim>(1);
    PrimitiveVectorDim dim_2 = static_cast<PrimitiveVectorDim>(2);
    PrimitiveVectorDim dim_3 = static_cast<PrimitiveVectorDim>(3);
    PrimitiveVectorDim dim_4 = static_cast<PrimitiveVectorDim>(4);
    PrimitiveVectorDim dim_10 = static_cast<PrimitiveVectorDim>(10);
    PrimitiveVectorDim dim_42 = static_cast<PrimitiveVectorDim>(42);
    SECTION("Test getters and setters") {
        PrimitiveVector vec;
        // Default value in the vector should be zero.
        REQUIRE(vec.get_dim_val(dim_42) == 0.f);
        // Able to set a random dim to a value.
        vec.set_dim_val(dim_42, 2.f);
        REQUIRE(vec.get_dim_val(dim_42) == 2.f);
        // Able to add a value to a dim.
        vec.add_val_to_dim(10.f, dim_42);
        REQUIRE(vec.get_dim_val(dim_42) == 12.f);
        // Try a negative number.
        vec.set_dim_val(dim_0, -2.f);
        REQUIRE(vec.get_dim_val(dim_0) == -2.f);
        vec.add_val_to_dim(-4.f, dim_42);
        REQUIRE(vec.get_dim_val(dim_42) == 8.f);
        // Try setting to zero.
        vec.set_dim_val(dim_42, 0.f);
        REQUIRE(vec.get_dim_val(dim_42) == 0.f);

        // Test clear method.
        vec.clear();
        REQUIRE(vec.get_dim_val(dim_42) == 0.f);
        REQUIRE(vec.get_dim_val(dim_0) == 0.f);
    }
    SECTION("Test operators") {
        PrimitiveVector vec1, vec2;

        // Equality:
        // Two empty vectors should be equal.
        REQUIRE(vec1 == vec2);
        vec1.set_dim_val(dim_0, 0.f);
        vec1.set_dim_val(dim_1, 1.f);
        vec1.set_dim_val(dim_2, 2.f);
        // Compare with self.
        REQUIRE(vec1 == vec1);
        // Set vec2 indirectly to vec 1
        vec2.set_dim_val(dim_0, 0.f);
        vec2.set_dim_val(dim_1, 1.f);
        vec2.set_dim_val(dim_2, 2.f);
        REQUIRE(vec1 == vec2);
        // Check commutivity
        REQUIRE(vec2 == vec1);
        // Check copy constructor.
        PrimitiveVector vec3 = vec1;
        REQUIRE(vec1 == vec3);
        // Check strange corner-case where 1 vec has more dims set than another.
        PrimitiveVector vec4 = vec1;
        vec4.set_dim_val(dim_10, 100.f);
        REQUIRE(!(vec4 == vec1));
        REQUIRE(!(vec1 == vec4));

        // Inequality:
        // Set vec2 to not be equal
        vec2.set_dim_val(dim_0, 3.f);
        REQUIRE(!(vec1 == vec2));
        REQUIRE(vec1 != vec2);
        REQUIRE(vec2 != vec1);
        vec2.set_dim_val(dim_0, 0.f);
        vec2.set_dim_val(dim_3, 3.f);
        REQUIRE(!(vec1 == vec2));
        REQUIRE(vec1 != vec2);
        // Set a random dim to 0. By default all dims are 0.
        vec2 = vec1;
        vec2.set_dim_val(dim_10, 0.f);
        REQUIRE(vec1 == vec2);

        // Accumulation:
        vec1.clear();
        REQUIRE(vec1 == PrimitiveVector());
        vec1.set_dim_val(dim_0, 0.f);
        vec1.set_dim_val(dim_1, 1.f);
        vec1.set_dim_val(dim_2, 2.f);
        vec2.clear();
        vec2.set_dim_val(dim_0, 3.f);
        vec2.set_dim_val(dim_1, 4.f);
        vec2.set_dim_val(dim_2, 5.f);
        vec1 += vec2;
        PrimitiveVector res;
        res.set_dim_val(dim_0, 3.f);
        res.set_dim_val(dim_1, 5.f);
        res.set_dim_val(dim_2, 7.f);
        REQUIRE(vec1 == res);
        // accumulate different dims
        vec1.clear();
        vec1.set_dim_val(dim_0, 10.f);
        vec2.clear();
        vec2.set_dim_val(dim_1, 20.f);
        vec1 += vec2;
        REQUIRE(vec1.get_dim_val(dim_0) == 10.f);
        REQUIRE(vec1.get_dim_val(dim_1) == 20.f);

        // Subtraction:
        vec1 -= vec2;
        REQUIRE(vec1.get_dim_val(dim_0) == 10.f);
        REQUIRE(vec1.get_dim_val(dim_1) == 0.f);
        res = vec1;
        res -= vec2;
        REQUIRE(vec1 - vec2 == res);

        // Element-wise multiplication:
        vec1.clear();
        vec1.set_dim_val(dim_0, 0.f);
        vec1.set_dim_val(dim_1, 1.f);
        vec1.set_dim_val(dim_2, 2.f);
        vec1 *= 2.f;
        REQUIRE(vec1.get_dim_val(dim_0) == 0.f);
        REQUIRE(vec1.get_dim_val(dim_1) == 2.f);
        REQUIRE(vec1.get_dim_val(dim_2) == 4.f);
    }
    SECTION("Test comparators") {
        PrimitiveVector vec1, vec2;
        // empty vector.
        vec2.set_dim_val(dim_0, 10.f);
        vec2.set_dim_val(dim_1, 20.f);
        REQUIRE(vec1 < vec2);
        // 1D case.
        vec1.clear();
        vec2.clear();
        vec1.set_dim_val(dim_0, 1.f);
        vec2.set_dim_val(dim_0, 2.f);
        REQUIRE(vec1 < vec2);
        vec1.set_dim_val(dim_0, 2.f);
        REQUIRE(!(vec1 < vec2));
        vec1.set_dim_val(dim_0, 3.f);
        REQUIRE(!(vec1 < vec2));
        // 2D case.
        vec1.clear();
        vec2.clear();
        vec1.set_dim_val(dim_0, 1.f);
        vec1.set_dim_val(dim_1, 1.f);
        vec2.set_dim_val(dim_0, 2.f);
        vec2.set_dim_val(dim_1, 2.f);
        REQUIRE(vec1 < vec2);
        // NOTE: This is somewhat special. Since 1 dimension is less for vec1
        //       it should still be less.
        vec1.set_dim_val(dim_0, 3.f);
        REQUIRE(vec1 < vec2);
        vec1.set_dim_val(dim_1, 3.f);
        REQUIRE(!(vec1 < vec2));
    }
    SECTION("Test methods") {
        PrimitiveVector vec1;
        // is_zero:
        // The default vector is zero.
        REQUIRE(vec1.is_zero());
        // Setting an element of the zero-vector to 0 is still a zero vector.
        vec1.set_dim_val(dim_0, 0.f);
        REQUIRE(vec1.is_zero());
        vec1.set_dim_val(dim_42, 0.f);
        REQUIRE(vec1.is_zero());
        vec1.set_dim_val(dim_42, 1.f);
        REQUIRE(!vec1.is_zero());
        REQUIRE(vec1.is_non_zero());
        vec1.set_dim_val(dim_42, 0.f);
        REQUIRE(vec1.is_zero());
        REQUIRE(!vec1.is_non_zero());

        // relu:
        vec1.clear();
        // Relu of the zero vector is still the zero vector.
        vec1.relu();
        REQUIRE(vec1.is_zero());
        // Relu of a negative vector is the zero vector.
        vec1.set_dim_val(dim_0, -1.f);
        vec1.set_dim_val(dim_1, -2.f);
        vec1.relu();
        REQUIRE(vec1.is_zero());
        // Relu of a positive vector is the same vector.
        vec1.set_dim_val(dim_0, 1.f);
        vec1.set_dim_val(dim_1, 2.f);
        PrimitiveVector vec2 = vec1;
        vec1.relu();
        REQUIRE(vec1 == vec2);
        // Standard Relu test.
        vec1.set_dim_val(dim_0, 1.f);
        vec1.set_dim_val(dim_1, 0.f);
        vec1.set_dim_val(dim_2, -4.f);
        vec1.set_dim_val(dim_3, 2.f);
        vec1.set_dim_val(dim_4, -5.f);
        vec2 = vec1;
        vec1.relu();
        vec2.set_dim_val(dim_2, 0.f);
        vec2.set_dim_val(dim_4, 0.f);
        REQUIRE(vec1 == vec2);

        // is_non_negative:
        vec1.clear();
        // The zero vector is non-negative.
        REQUIRE(vec1.is_non_negative());
        vec1.set_dim_val(dim_0, 0.f);
        REQUIRE(vec1.is_non_negative());
        // Positive vector is non-negative
        vec1.set_dim_val(dim_0, 1.f);
        REQUIRE(vec1.is_non_negative());
        vec1.set_dim_val(dim_1, 2.f);
        REQUIRE(vec1.is_non_negative());
        // Negative vector is negative.
        vec2.clear();
        vec2.set_dim_val(dim_0, -1.f);
        REQUIRE(!vec2.is_non_negative());
        vec2.set_dim_val(dim_1, -2.f);
        REQUIRE(!vec2.is_non_negative());
        // Mixed positive and negative vector is not non-negative.
        vec2.set_dim_val(dim_1, 2.f);
        REQUIRE(!vec2.is_non_negative());
        vec2.set_dim_val(dim_0, 1.f);
        REQUIRE(vec1.is_non_negative());

        // manhattan_norm:
        vec1.clear();
        // Manhatten norm of the zero vector is zero.
        REQUIRE(vec1.manhattan_norm() == 0.f);
        // Manhatten norm of a non-negative vector is the sum of its dims.
        vec1.set_dim_val(dim_0, 1.f);
        REQUIRE(vec1.manhattan_norm() == 1.f);
        vec1.set_dim_val(dim_1, 2.f);
        vec1.set_dim_val(dim_2, 3.f);
        vec1.set_dim_val(dim_3, 4.f);
        vec1.set_dim_val(dim_4, 5.f);
        REQUIRE(vec1.manhattan_norm() == 15.f);
        // Manhatten norm of a negative vector is the sum of the absolute value
        // of its dims.
        vec2 = vec1;
        vec2 *= -1.f;
        REQUIRE(vec2.manhattan_norm() == vec1.manhattan_norm());

        // sum:
        vec1.clear();
        // Sum of the zero vector is zero.
        REQUIRE(vec1.sum() == 0.f);
        // Sum of a non-negative vector is the sum of its dims.
        vec1.set_dim_val(dim_0, 1.f);
        REQUIRE(vec1.sum() == 1.f);
        vec1.set_dim_val(dim_1, 2.f);
        vec1.set_dim_val(dim_2, 3.f);
        vec1.set_dim_val(dim_3, 4.f);
        vec1.set_dim_val(dim_4, 5.f);
        REQUIRE(vec1.sum() == 15.f);
        // Sum of a negative vector is the opposite of the sum of the absolute
        // value of its dims.
        vec2 = vec1;
        vec2 *= -1.f;
        REQUIRE(vec2.sum() == -1.f * vec1.sum());

        // Projection:
        // Basic example:
        vec1.clear();
        vec1.set_dim_val(dim_0, 12.f);
        vec1.set_dim_val(dim_1, 32.f);
        vec1.set_dim_val(dim_2, 8.f);
        vec1.set_dim_val(dim_3, 2.f);
        vec2.clear();
        vec2.set_dim_val(dim_0, 2.f);
        vec2.set_dim_val(dim_2, 2.f);
        vec1.project(vec2);
        PrimitiveVector res;
        res.set_dim_val(dim_0, 12.f);
        res.set_dim_val(dim_2, 8.f);
        REQUIRE(vec1 == res);
        // Projecting onto the same vector again should give the same answer.
        vec1.project(vec2);
        REQUIRE(vec1 == res);
        // Projecting onto the same dimensions should not change the vector.
        vec1.clear();
        vec1.set_dim_val(dim_0, 1.f);
        vec1.set_dim_val(dim_1, 2.f);
        vec2.clear();
        vec2.set_dim_val(dim_0, 3.f);
        vec2.set_dim_val(dim_1, 4.f);
        res = vec1;
        vec1.project(vec2);
        REQUIRE(vec1 == res);
        // Projecting onto higher dimensions should not change the vector.
        vec2.set_dim_val(dim_2, 5.f);
        res = vec1;
        vec1.project(vec2);
        REQUIRE(vec1 == res);

        // Max of two vectors:
        // The max of the zero vectors is the zero vector.
        vec1.clear();
        vec2.clear();
        res = PrimitiveVector::max(vec1, vec2);
        REQUIRE(res.is_zero());
        // The max of a non-negative vector with the zero vector is the non-
        // negative vector.
        vec1.set_dim_val(dim_0, 1.f);
        res = PrimitiveVector::max(vec1, vec2);
        REQUIRE(res == vec1);
        res = PrimitiveVector::max(vec2, vec1);
        REQUIRE(res == vec1);
        // The max of a negative vector with the zero vector is the zero vector.
        vec1.set_dim_val(dim_0, -1.f);
        res = PrimitiveVector::max(vec1, vec2);
        REQUIRE(res.is_zero());
        // Basic test:
        // max(<5, 9, 0>, <3, 10, -2>) = <5, 10, 0>
        vec1.clear();
        vec1.set_dim_val(dim_0, 5.f);
        vec1.set_dim_val(dim_1, 9.f);
        vec1.set_dim_val(dim_2, 0.f);
        vec2.clear();
        vec2.set_dim_val(dim_0, 3.f);
        vec2.set_dim_val(dim_1, 10.f);
        vec2.set_dim_val(dim_2, -2.f);
        PrimitiveVector golden;
        golden.set_dim_val(dim_0, 5.f);
        golden.set_dim_val(dim_1, 10.f);
        golden.set_dim_val(dim_2, 0.f);
        res = PrimitiveVector::max(vec1, vec2);
        REQUIRE(res == golden);
        res = PrimitiveVector::max(vec2, vec1);
        REQUIRE(res == golden);
    }

    SECTION("Test more operators and methods") {
        PrimitiveVector vec1, vec2;

        // Subtract value from dimension
        vec1.set_dim_val(dim_0, 5.f);
        vec1.subtract_val_from_dim(3.f, dim_0);
        REQUIRE(vec1.get_dim_val(dim_0) == 2.f);

        // Element-wise addition operator
        vec1.clear();
        vec1.set_dim_val(dim_0, 1.f);
        vec1.set_dim_val(dim_1, 2.f);
        vec2.clear();
        vec2.set_dim_val(dim_0, 3.f);
        vec2.set_dim_val(dim_1, 4.f);
        PrimitiveVector vec_sum = vec1 + vec2;
        REQUIRE(vec_sum.get_dim_val(dim_0) == 4.f);
        REQUIRE(vec_sum.get_dim_val(dim_1) == 6.f);

        // Element-wise division operator
        vec1.clear();
        vec1.set_dim_val(dim_0, 10.f);
        vec1.set_dim_val(dim_1, 20.f);
        vec1 /= 2.f;
        REQUIRE(vec1.get_dim_val(dim_0) == 5.f);
        REQUIRE(vec1.get_dim_val(dim_1) == 10.f);

        // Element-wise division operator (const)
        vec1.clear();
        vec1.set_dim_val(dim_0, 10.f);
        vec1.set_dim_val(dim_1, 20.f);
        PrimitiveVector vec_div = vec1 / 2.f;
        REQUIRE(vec_div.get_dim_val(dim_0) == 5.f);
        REQUIRE(vec_div.get_dim_val(dim_1) == 10.f);

        // Get non-zero dimensions
        vec1.clear();
        vec1.set_dim_val(dim_0, 1.f);
        vec1.set_dim_val(dim_2, 3.f);
        std::vector<PrimitiveVectorDim> non_zero_dims = vec1.get_non_zero_dims();
        REQUIRE(std::find(non_zero_dims.begin(), non_zero_dims.end(), dim_0) != non_zero_dims.end());
        REQUIRE(std::find(non_zero_dims.begin(), non_zero_dims.end(), dim_2) != non_zero_dims.end());
        REQUIRE(std::find(non_zero_dims.begin(), non_zero_dims.end(), dim_1) == non_zero_dims.end());

        // Test orthogonal vectors
        vec1.clear();
        vec2.clear();
        vec1.set_dim_val(dim_0, 1.f);
        vec2.set_dim_val(dim_1, 2.f);
        REQUIRE(vec1.are_dims_disjoint(vec2));
        vec2.set_dim_val(dim_0, 3.f);
        REQUIRE(!vec1.are_dims_disjoint(vec2));
    }

    SECTION("Test dims range") {
        PrimitiveVector vec;
        // The zero vector has no stored dims.
        REQUIRE(vec.dims().size() == 0);

        // Setting a dim stores every dim up to and including it.
        vec.set_dim_val(dim_3, 1.f);
        REQUIRE(vec.dims().size() == 4);
        size_t expected_id = 0;
        for (PrimitiveVectorDim dim : vec.dims()) {
            REQUIRE(size_t(dim) == expected_id);
            expected_id++;
        }
        REQUIRE(expected_id == 4);
    }

    SECTION("Test subtract_and_relu") {
        PrimitiveVector vec1, vec2;

        // Standard test:
        // relu(<5, 1, 0, -2> - <3, 4, -1, -5>) = <2, 0, 1, 3>
        vec1.set_dim_val(dim_0, 5.f);
        vec1.set_dim_val(dim_1, 1.f);
        vec1.set_dim_val(dim_2, 0.f);
        vec1.set_dim_val(dim_3, -2.f);
        vec2.set_dim_val(dim_0, 3.f);
        vec2.set_dim_val(dim_1, 4.f);
        vec2.set_dim_val(dim_2, -1.f);
        vec2.set_dim_val(dim_3, -5.f);
        PrimitiveVector golden;
        golden.set_dim_val(dim_0, 2.f);
        golden.set_dim_val(dim_1, 0.f);
        golden.set_dim_val(dim_2, 1.f);
        golden.set_dim_val(dim_3, 3.f);
        PrimitiveVector res = vec1;
        res.subtract_and_relu(vec2);
        REQUIRE(res == golden);
        REQUIRE(res.is_non_negative());

        // Matches operator-= followed by relu.
        PrimitiveVector expected = vec1;
        expected -= vec2;
        expected.relu();
        REQUIRE(res == expected);

        // rhs has more dims than this vector.
        vec1.clear();
        vec1.set_dim_val(dim_0, 4.f);
        vec2.clear();
        vec2.set_dim_val(dim_0, 1.f);
        vec2.set_dim_val(dim_2, -3.f);
        vec2.set_dim_val(dim_4, 2.f);
        res = vec1;
        res.subtract_and_relu(vec2);
        REQUIRE(res.get_dim_val(dim_0) == 3.f);
        REQUIRE(res.get_dim_val(dim_1) == 0.f);
        REQUIRE(res.get_dim_val(dim_2) == 3.f);
        REQUIRE(res.get_dim_val(dim_3) == 0.f);
        REQUIRE(res.get_dim_val(dim_4) == 0.f);

        // This vector has more dims than rhs.
        vec1.clear();
        vec1.set_dim_val(dim_0, 1.f);
        vec1.set_dim_val(dim_3, -2.f);
        vec1.set_dim_val(dim_4, 6.f);
        vec2.clear();
        vec2.set_dim_val(dim_0, 2.f);
        res = vec1;
        res.subtract_and_relu(vec2);
        REQUIRE(res.get_dim_val(dim_0) == 0.f);
        REQUIRE(res.get_dim_val(dim_3) == 0.f);
        REQUIRE(res.get_dim_val(dim_4) == 6.f);

        // Subtracting the zero vector is the same as relu.
        res = vec1;
        res.subtract_and_relu(PrimitiveVector());
        expected = vec1;
        expected.relu();
        REQUIRE(res == expected);

        // Subtracting a vector from itself gives the zero vector.
        res = vec1;
        res.subtract_and_relu(res);
        REQUIRE(res.is_zero());
    }

    SECTION("Test set_relu_of_difference") {
        PrimitiveVector vec1, vec2;

        // Standard test:
        // relu(<5, 1, 0, -2> - <3, 4, -1, -5>) = <2, 0, 1, 3>
        vec1.set_dim_val(dim_0, 5.f);
        vec1.set_dim_val(dim_1, 1.f);
        vec1.set_dim_val(dim_2, 0.f);
        vec1.set_dim_val(dim_3, -2.f);
        vec2.set_dim_val(dim_0, 3.f);
        vec2.set_dim_val(dim_1, 4.f);
        vec2.set_dim_val(dim_2, -1.f);
        vec2.set_dim_val(dim_3, -5.f);
        PrimitiveVector golden;
        golden.set_dim_val(dim_0, 2.f);
        golden.set_dim_val(dim_1, 0.f);
        golden.set_dim_val(dim_2, 1.f);
        golden.set_dim_val(dim_3, 3.f);
        PrimitiveVector res;
        res.set_relu_of_difference(vec1, vec2);
        REQUIRE(res == golden);

        // Matches lhs - rhs followed by relu.
        PrimitiveVector expected = vec1 - vec2;
        expected.relu();
        REQUIRE(res == expected);

        // The inputs are not modified.
        REQUIRE(vec1.get_dim_val(dim_0) == 5.f);
        REQUIRE(vec2.get_dim_val(dim_0) == 3.f);

        // Old values in the result are overwritten, including dims beyond
        // the size of both inputs.
        res.clear();
        res.set_dim_val(dim_0, 100.f);
        res.set_dim_val(dim_10, 100.f);
        vec1.clear();
        vec1.set_dim_val(dim_0, 1.f);
        vec2.clear();
        vec2.set_dim_val(dim_1, -2.f);
        res.set_relu_of_difference(vec1, vec2);
        REQUIRE(res.get_dim_val(dim_0) == 1.f);
        REQUIRE(res.get_dim_val(dim_1) == 2.f);
        REQUIRE(res.get_dim_val(dim_10) == 0.f);
        expected = vec1 - vec2;
        expected.relu();
        REQUIRE(res == expected);

        // lhs has more dims than rhs.
        vec1.clear();
        vec1.set_dim_val(dim_0, 1.f);
        vec1.set_dim_val(dim_4, 7.f);
        vec2.clear();
        vec2.set_dim_val(dim_0, 3.f);
        res.clear();
        res.set_relu_of_difference(vec1, vec2);
        REQUIRE(res.get_dim_val(dim_0) == 0.f);
        REQUIRE(res.get_dim_val(dim_4) == 7.f);

        // rhs has more dims than lhs.
        res.clear();
        res.set_relu_of_difference(vec2, vec1);
        REQUIRE(res.get_dim_val(dim_0) == 2.f);
        REQUIRE(res.get_dim_val(dim_4) == 0.f);

        // The result may be the same object as lhs or rhs.
        vec1.clear();
        vec1.set_dim_val(dim_0, 5.f);
        vec1.set_dim_val(dim_1, -1.f);
        vec2.clear();
        vec2.set_dim_val(dim_0, 2.f);
        vec2.set_dim_val(dim_1, -4.f);
        expected = vec1 - vec2;
        expected.relu();
        res = vec1;
        res.set_relu_of_difference(res, vec2);
        REQUIRE(res == expected);
        res = vec2;
        res.set_relu_of_difference(vec1, res);
        REQUIRE(res == expected);
    }

    SECTION("Test can_fit and projected_manhattan_norm (inline and heap)") {
        PrimitiveVector cap, mass;
        cap.set_dim_val(dim_0, 10.f);
        cap.set_dim_val(dim_2, 5.f);
        mass.set_dim_val(dim_0, 4.f);
        mass.set_dim_val(dim_2, 5.f);
        REQUIRE(cap.can_fit(mass));

        // Missing or insufficient dim fails can_fit.
        mass.set_dim_val(dim_1, 1.f);
        REQUIRE(!cap.can_fit(mass));

        // Spilling beyond inline storage (>8 dims).
        cap.set_dim_val(dim_1, 2.f);
        cap.set_dim_val(dim_10, 3.f);
        mass.set_dim_val(dim_10, 3.f);
        REQUIRE(cap.can_fit(mass));
        mass.set_dim_val(dim_10, 3.5f);
        REQUIRE(!cap.can_fit(mass));
        mass.set_dim_val(dim_42, 1.f);
        REQUIRE(!cap.can_fit(mass));

        // projected_manhattan_norm matches project() + manhattan_norm().
        PrimitiveVector vec, mask;
        vec.set_dim_val(dim_0, -12.f);
        vec.set_dim_val(dim_1, 32.f);
        vec.set_dim_val(dim_2, 8.f);
        vec.set_dim_val(dim_10, -4.f);
        mask.set_dim_val(dim_0, 1.f);
        mask.set_dim_val(dim_2, 2.f);
        mask.set_dim_val(dim_10, 1.f);
        PrimitiveVector projected = vec;
        projected.project(mask);
        REQUIRE(vec.projected_manhattan_norm(mask) == projected.manhattan_norm());
        REQUIRE(vec.projected_manhattan_norm(mask) == 24.f);

        // Shrinking back from heap to inline via project preserves values.
        PrimitiveVector small_mask;
        small_mask.set_dim_val(dim_2, 1.f);
        REQUIRE(vec.projected_manhattan_norm(small_mask) == 8.f);
        vec.project(small_mask);
        REQUIRE(vec.get_dim_val(dim_2) == 8.f);
        REQUIRE(vec.get_dim_val(dim_0) == 0.f);
        REQUIRE(vec.get_dim_val(dim_10) == 0.f);

        // Explicit inline/heap boundary (dim 7 inline vs dim 8 heap spill).
        PrimitiveVectorDim dim_7 = static_cast<PrimitiveVectorDim>(7);
        PrimitiveVectorDim dim_8 = static_cast<PrimitiveVectorDim>(8);
        PrimitiveVector boundary;
        boundary.set_dim_val(dim_7, 7.f);
        REQUIRE(boundary.get_dim_val(dim_7) == 7.f);
        REQUIRE(boundary.get_dim_val(dim_8) == 0.f);
        boundary.set_dim_val(dim_8, 8.f);
        REQUIRE(boundary.get_dim_val(dim_7) == 7.f);
        REQUIRE(boundary.get_dim_val(dim_8) == 8.f);
    }

    SECTION("Test move semantics on inline and heap-spilled vectors") {
        // Inline move-construct and move-assign.
        PrimitiveVector inline_src;
        inline_src.set_dim_val(dim_0, 1.5f);
        inline_src.set_dim_val(dim_4, 4.5f);
        PrimitiveVector inline_dst(std::move(inline_src));
        REQUIRE(inline_dst.get_dim_val(dim_0) == 1.5f);
        REQUIRE(inline_dst.get_dim_val(dim_4) == 4.5f);
        REQUIRE(inline_src.is_zero());
        REQUIRE(inline_src.dims().size() == 0);
        inline_src.set_dim_val(dim_1, 2.f);
        REQUIRE(inline_src.get_dim_val(dim_1) == 2.f);

        // Heap-spilled (>8 dims) move-construct, move-assign, and reuse.
        PrimitiveVector heap_src;
        heap_src.set_dim_val(dim_0, 3.f);
        heap_src.set_dim_val(dim_10, 11.f);
        heap_src.set_dim_val(dim_42, 43.f);
        PrimitiveVector heap_dst(std::move(heap_src));
        REQUIRE(heap_dst.get_dim_val(dim_0) == 3.f);
        REQUIRE(heap_dst.get_dim_val(dim_10) == 11.f);
        REQUIRE(heap_dst.get_dim_val(dim_42) == 43.f);
        REQUIRE(heap_src.is_zero());
        REQUIRE(heap_src.dims().size() == 0);
        REQUIRE(heap_src.get_dim_val(dim_42) == 0.f);
        heap_src.set_dim_val(dim_2, 9.f);
        REQUIRE(heap_src.get_dim_val(dim_2) == 9.f);

        PrimitiveVector heap_assigned;
        heap_assigned.set_dim_val(dim_1, 1.f);
        heap_assigned = std::move(heap_dst);
        REQUIRE(heap_assigned.get_dim_val(dim_0) == 3.f);
        REQUIRE(heap_assigned.get_dim_val(dim_10) == 11.f);
        REQUIRE(heap_assigned.get_dim_val(dim_42) == 43.f);
        REQUIRE(heap_dst.is_zero());
        REQUIRE(heap_dst.dims().size() == 0);
        heap_dst.set_dim_val(dim_10, 5.f);
        REQUIRE(heap_dst.get_dim_val(dim_10) == 5.f);
    }
}

} // namespace
