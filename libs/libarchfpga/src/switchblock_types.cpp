#include "switchblock_types.h"

const std::unordered_map<char, e_side> CHAR_SIDE_MAP = {
    {'T', TOP},
    {'t', TOP},
    {'R', RIGHT},
    {'r', RIGHT},
    {'B', BOTTOM},
    {'b', BOTTOM},
    {'L', LEFT},
    {'l', LEFT}};

const std::unordered_map<std::string, e_sb_location> SB_LOCATION_STRING_MAP = {
    {"EVERYWHERE", e_sb_location::E_EVERYWHERE},
    {"PERIMETER", e_sb_location::E_PERIMETER},
    {"CORE", e_sb_location::E_CORE},
    {"CORNER", e_sb_location::E_CORNER},
    {"FRINGE", e_sb_location::E_FRINGE},
    {"XY_SPECIFIED", e_sb_location::E_XY_SPECIFIED}};

e_switch_block_type switch_block_type_from_str(const std::string& str) {
    if (str == "full") {
        return e_switch_block_type::FULL;
    } else if (str == "subset") {
        return e_switch_block_type::SUBSET;
    } else if (str == "wilton") {
        return e_switch_block_type::WILTON;
    } else if (str == "universal") {
        return e_switch_block_type::UNIVERSAL;
    } else if (str == "custom") {
        return e_switch_block_type::CUSTOM;
    }

    return e_switch_block_type::UNKNOWN;
}
