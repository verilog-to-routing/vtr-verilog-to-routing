#include "vib_inf.h"
#include "vtr_log.h"
#include "vtr_assert.h"

VibInf::VibInf() {
    name_.clear();
    pbtype_name_.clear();
    seg_group_num_ = 0;
    switch_idx_ = -1;
    seg_groups_.clear();
    first_stages_.clear();
    second_stages_.clear();
}

void VibInf::set_name(const std::string& name) {
    VTR_ASSERT(!name.empty());
    name_ = name;
}

void VibInf::set_pbtype_name(const std::string& pbtype_name) {
    VTR_ASSERT(!pbtype_name.empty());
    pbtype_name_ = pbtype_name;
}

void VibInf::set_seg_group_num(const int seg_group_num) {
    VTR_ASSERT(seg_group_num >= 0);
    seg_group_num_ = seg_group_num;
}

void VibInf::set_switch_idx(const int switch_idx) {
    VTR_ASSERT(switch_idx != -1);
    switch_idx_ = switch_idx;
}

void VibInf::set_switch_name(const std::string& switch_name) {
    VTR_ASSERT(!switch_name.empty());
    switch_name_ = switch_name;
}

void VibInf::set_seg_groups(const std::vector<t_seg_group>& seg_groups) {
    VTR_ASSERT(!seg_groups.empty());
    seg_groups_ = seg_groups;
}

void VibInf::push_seg_group(const t_seg_group& seg_group) {
    VTR_ASSERT(!seg_group.name.empty());
    seg_groups_.push_back(seg_group);
}

void VibInf::set_first_stages(const std::vector<t_first_stage_mux_inf>& first_stages) {
    VTR_ASSERT(!first_stages.empty());
    first_stages_ = first_stages;
}

void VibInf::push_first_stage(const t_first_stage_mux_inf& first_stage) {
    VTR_ASSERT(!first_stage.mux_name.empty());
    first_stages_.push_back(first_stage);
}

void VibInf::set_second_stages(const std::vector<t_second_stage_mux_inf>& second_stages) {
    VTR_ASSERT(!second_stages.empty());
    second_stages_ = second_stages;
}

void VibInf::push_second_stage(const t_second_stage_mux_inf& second_stage) {
    VTR_ASSERT(!second_stage.mux_name.empty());
    second_stages_.push_back(second_stage);
}

std::string VibInf::get_name() const {
    VTR_ASSERT(!name_.empty());
    return name_;
}

std::string VibInf::get_pbtype_name() const {
    VTR_ASSERT(!pbtype_name_.empty());
    return pbtype_name_;
}

int VibInf::get_seg_group_num() const {
    VTR_ASSERT(seg_group_num_ >= 0);
    return seg_group_num_;
}

int VibInf::get_switch_idx() const {
    VTR_ASSERT(switch_idx_ != -1);
    return switch_idx_;
}

std::string VibInf::get_switch_name() const {
    VTR_ASSERT(!switch_name_.empty());
    return switch_name_;
}

std::vector<t_seg_group> VibInf::get_seg_groups() const {
    VTR_ASSERT(!seg_groups_.empty());
    return seg_groups_;
}

std::vector<t_first_stage_mux_inf> VibInf::get_first_stages() const {
    VTR_ASSERT(!first_stages_.empty());
    return first_stages_;
}

std::vector<t_second_stage_mux_inf> VibInf::get_second_stages() const {
    VTR_ASSERT(!second_stages_.empty());
    return second_stages_;
}

size_t VibInf::mux_index_by_name(const std::string& name) const {
    for (size_t i_mux = 0; i_mux < first_stages_.size(); ++i_mux) {
        if (name == first_stages_[i_mux].mux_name) {
            return i_mux;
        }
    }
    VTR_LOG_ERROR("No mux named %s!", name.c_str());

    return size_t(-1);
}

VibDeviceGrid::VibDeviceGrid(std::string grid_name, vtr::NdMatrix<const VibInf*, 3> vib_grid)
    : name_(std::move(grid_name))
    , vib_grid_(std::move(vib_grid)) {
}

size_t VibDeviceGrid::num_mux_nodes(size_t layer, size_t x, size_t y) const {
    return vib_grid_[layer][x][y]->get_first_stages().size();
}

std::string VibDeviceGrid::mux_node_name(size_t layer, size_t x, size_t y, size_t mux_index) const {
    return vib_grid_[layer][x][y]->get_first_stages()[mux_index].mux_name;
}

std::string VibDeviceGrid::vib_pbtype_name(size_t layer, size_t x, size_t y) const {
    return vib_grid_[layer][x][y]->get_pbtype_name();
}
