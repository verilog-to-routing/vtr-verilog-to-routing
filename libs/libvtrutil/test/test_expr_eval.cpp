#include <limits>

#include "catch2/catch_test_macros.hpp"

#include "vtr_expr_eval.h"

TEST_CASE("Simple Expressions", "[vtr_expr_eval]") {
    vtr::FormulaParser parser;
    vtr::t_formula_data vars;

    REQUIRE(parser.parse_formula("0", vars) == 0);
    REQUIRE(parser.parse_formula("42", vars) == 42);

    REQUIRE(parser.parse_formula("5 + 2", vars) == 7);
    REQUIRE(parser.parse_formula("5 + 10", vars) == 15);
    REQUIRE(parser.parse_formula("5 - 2", vars) == 3);
    REQUIRE(parser.parse_formula("5 - 10", vars) == -5);

    REQUIRE(parser.parse_formula("5 * 5", vars) == 25);
    REQUIRE(parser.parse_formula("5 / 5", vars) == 1);

    //Floor arithmetic
    REQUIRE(parser.parse_formula("5 / 10", vars) == 0);
    REQUIRE(parser.parse_formula("10 / 9", vars) == 1);

    REQUIRE(parser.parse_formula("5 % 10", vars) == 5);
    REQUIRE(parser.parse_formula("10 % 9", vars) == 1);

    REQUIRE(parser.parse_formula("5 < 10", vars) == 1);
    REQUIRE(parser.parse_formula("20 < 10", vars) == 0);

    REQUIRE(parser.parse_formula("5 > 10", vars) == 0);
    REQUIRE(parser.parse_formula("20 > 10", vars) == 1);
}

TEST_CASE("Negative Literals", "[vtr_expr_eval]") {
    //TODO: Currently unsupported, should support in the future...
    //REQUIRE(parser.parse_formula("-5 + 10", vars) == 5);
    //REQUIRE(parser.parse_formula("-10 + 5", vars) == -5);
    //REQUIRE(parser.parse_formula("-1", vars) == -1);
}

TEST_CASE("Bracket Expressions", "[vtr_expr_eval]") {
    vtr::FormulaParser parser;
    vtr::t_formula_data vars;

    REQUIRE(parser.parse_formula("20 / (4 + 1)", vars) == 4);
    REQUIRE(parser.parse_formula("(20 / 5) + 1", vars) == 5);
    REQUIRE(parser.parse_formula("20 / 5 + 1", vars) == 5);
}

TEST_CASE("Variable Expressions", "[vtr_expr_eval]") {
    vtr::FormulaParser parser;
    vtr::t_formula_data vars;
    vars.set_var_value("x", 5);
    vars.set_var_value("y", 10);

    REQUIRE(parser.parse_formula("x", vars) == 5);
    REQUIRE(parser.parse_formula("y", vars) == 10);

    REQUIRE(parser.parse_formula("x + y", vars) == 15);
    REQUIRE(parser.parse_formula("y + x", vars) == 15);

    REQUIRE(parser.parse_formula("x - y", vars) == -5);
    REQUIRE(parser.parse_formula("y - x", vars) == 5);

    REQUIRE(parser.parse_formula("x * y", vars) == 50);
    REQUIRE(parser.parse_formula("y * x", vars) == 50);

    REQUIRE(parser.parse_formula("x / y", vars) == 0);
    REQUIRE(parser.parse_formula("y / x", vars) == 2);
}

TEST_CASE("Function Expressions", "[vtr_expr_eval]") {
    vtr::FormulaParser parser;
    vtr::t_formula_data vars;

    REQUIRE(parser.parse_formula("min(5, 2)", vars) == 2);
    REQUIRE(parser.parse_formula("min(2, 5)", vars) == 2);
    //REQUIRE(parser.parse_formula("min(-5, 2)", vars) == -5); //Negative literals currently unsupported
    //REQUIRE(parser.parse_formula("min(-2, 5)", vars) == -2);

    REQUIRE(parser.parse_formula("max(5, 2)", vars) == 5);
    REQUIRE(parser.parse_formula("max(2, 5)", vars) == 5);
    //REQUIRE(parser.parse_formula("max(-5, 2)", vars) == 2); //Negative literals currently unsupported
    //REQUIRE(parser.parse_formula("max(-2, 5)", vars) == 5);

    REQUIRE(parser.parse_formula("gcd(20, 25)", vars) == 5);
    REQUIRE(parser.parse_formula("lcm(20, 25)", vars) == 100);
}

TEST_CASE("Operator Precedence", "[vtr_expr_eval]") {
    vtr::FormulaParser parser;
    vtr::t_formula_data vars;
    vars.set_var_value("t", 9);
    vars.set_var_value("W", 10);

    // The formulas without brackets give a different result if their operators are grouped the other way
    SECTION("Multiplication, division and modulo before addition and subtraction") {
        REQUIRE(parser.parse_formula("2 + 3 * 4", vars) == 14);
        REQUIRE(parser.parse_formula("7 - 5 % 3", vars) == 5);
    }
    SECTION("Addition and subtraction before comparisons") {
        REQUIRE(parser.parse_formula("t==W-1", vars) == 1);
        REQUIRE(parser.parse_formula("t<W/2+1", vars) == 0);
        REQUIRE(parser.parse_formula("t > W - 2", vars) == 1);
        REQUIRE(parser.parse_formula("t <= W - 2", vars) == 0);
        REQUIRE(parser.parse_formula("t >= W + 1", vars) == 0);
    }
    SECTION("Relational operators before equality") {
        REQUIRE(parser.parse_formula("1 == 3 > 2", vars) == 1);
        REQUIRE(parser.parse_formula("5 == 5 < 4", vars) == 0);
    }
    SECTION("Addition before +=") {
        // The first call stores 5, and the second one checks that the value has increased by 2 (and clears the stored value)
        REQUIRE(parser.parse_formula("5 += 1 + 1", vars) == 0);
        REQUIRE(parser.parse_formula("7 += 1 + 1", vars) == 1);
    }
    SECTION("Equality before logical and") {
        REQUIRE(parser.parse_formula("2 == 2 && 3", vars) == 1);
        REQUIRE(parser.parse_formula("3 && 2 == 2", vars) == 1);
    }
    SECTION("Logical and before logical or") {
        REQUIRE(parser.parse_formula("1 || 0 && 0", vars) == 1);
        REQUIRE(parser.parse_formula("0 && 0 || 1", vars) == 1);
    }
    SECTION("Operators of equal precedence are evaluated left to right") {
        REQUIRE(parser.parse_formula("10 - 4 - 3", vars) == 3);
        REQUIRE(parser.parse_formula("20 / 5 * 2", vars) == 8);
        REQUIRE(parser.parse_formula("3 > 2 > 1", vars) == 0);
    }
    SECTION("Brackets override the precedence") {
        REQUIRE(parser.parse_formula("(1 || 0) && 0", vars) == 0);
        REQUIRE(parser.parse_formula("(t==W)-1", vars) == -1);
    }
    SECTION("Functions") {
        REQUIRE(parser.parse_formula("min(t, W) == W - 1 && max(t, W) == W", vars) == 1);
    }
}

TEST_CASE("Empty Expressions", "[vtr_expr_eval]") {
    vtr::FormulaParser parser;
    vtr::t_formula_data vars;

    REQUIRE_THROWS_AS(parser.parse_formula("", vars), vtr::VtrError);
    REQUIRE_THROWS_AS(parser.parse_formula("  ", vars), vtr::VtrError);
}

TEST_CASE("Missing Operands", "[vtr_expr_eval]") {
    vtr::FormulaParser parser;
    vtr::t_formula_data vars;
    vars.set_var_value("t", 0);

    REQUIRE_THROWS_AS(parser.parse_formula("t==", vars), vtr::VtrError);
    REQUIRE_THROWS_AS(parser.parse_formula("t%", vars), vtr::VtrError);
    REQUIRE_THROWS_AS(parser.parse_formula("-1", vars), vtr::VtrError); // Unary minus is unsupported
    REQUIRE_THROWS_AS(parser.parse_formula("1 + + 2", vars), vtr::VtrError);
}

TEST_CASE("Division by Zero", "[vtr_expr_eval]") {
    vtr::FormulaParser parser;
    vtr::t_formula_data vars;
    vars.set_var_value("x", 0);

    REQUIRE_THROWS_AS(parser.parse_formula("5 / 0", vars), vtr::VtrError);
    REQUIRE_THROWS_AS(parser.parse_formula("5 % 0", vars), vtr::VtrError);
    REQUIRE_THROWS_AS(parser.parse_formula("5 / x", vars), vtr::VtrError);
    REQUIRE_THROWS_AS(parser.parse_formula("5 % (x * 2)", vars), vtr::VtrError);
}
