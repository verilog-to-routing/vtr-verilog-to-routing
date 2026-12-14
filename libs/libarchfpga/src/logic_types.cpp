/**
 * @file
 * @author  Alex Singer
 * @date    April 2025
 * @brief   Implementation of the LogicalModels data structure.
 */

#include "logic_types.h"
#include "vtr_assert.h"
#include "vtr_util.h"

/**
 * @brief Frees all the model ports in a linked list
 */
static void free_arch_model_ports(t_model_ports* model_ports);

/**
 * @brief Frees the specified model_port, and returns the next model_port (if
 *        any) in the linked list
 */
static t_model_ports* free_arch_model_port(t_model_ports* model_port);

LogicalModels::LogicalModels() {
    // Create the logical models. These must be created first and stored at the
    // start of the list of models.
    VTR_ASSERT_MSG(all_models().size() == 0,
                   "The first models created must be the library models");
    //INPAD
    {
        LogicalModelId inpad_model_id = create_logical_model(MODEL_INPUT);
        VTR_ASSERT_OPT(inpad_model_id == MODEL_INPUT_ID);
        t_model& inpad_model = get_model(inpad_model_id);

        inpad_model.inputs = nullptr;

        inpad_model.instances = nullptr;

        inpad_model.outputs = new t_model_ports;
        inpad_model.outputs->dir = OUT_PORT;
        inpad_model.outputs->name = vtr::strdup("inpad");
        inpad_model.outputs->next = nullptr;
        inpad_model.outputs->size = 1;
        inpad_model.outputs->min_size = 1;
        inpad_model.outputs->index = 0;
        inpad_model.outputs->is_clock = false;
    }

    //OUTPAD
    {
        LogicalModelId outpad_model_id = create_logical_model(MODEL_OUTPUT);
        VTR_ASSERT_OPT(outpad_model_id == MODEL_OUTPUT_ID);
        t_model& outpad_model = get_model(outpad_model_id);

        outpad_model.inputs = new t_model_ports;
        outpad_model.inputs->dir = IN_PORT;
        outpad_model.inputs->name = vtr::strdup("outpad");
        outpad_model.inputs->next = nullptr;
        outpad_model.inputs->size = 1;
        outpad_model.inputs->min_size = 1;
        outpad_model.inputs->index = 0;
        outpad_model.inputs->is_clock = false;

        outpad_model.instances = nullptr;

        outpad_model.outputs = nullptr;
    }

    //LATCH
    {
        LogicalModelId latch_model_id = create_logical_model(MODEL_LATCH);
        VTR_ASSERT_OPT(latch_model_id == MODEL_LATCH_ID);
        t_model& latch_model = get_model(latch_model_id);
        t_model_ports* latch_model_input_port_1 = new t_model_ports;
        t_model_ports* latch_model_input_port_2 = new t_model_ports;

        latch_model.inputs = latch_model_input_port_1;
        latch_model_input_port_1->dir = IN_PORT;
        latch_model_input_port_1->name = vtr::strdup("D");
        latch_model_input_port_1->next = latch_model_input_port_2;
        latch_model_input_port_1->size = 1;
        latch_model_input_port_1->min_size = 1;
        latch_model_input_port_1->index = 0;
        latch_model_input_port_1->is_clock = false;
        latch_model_input_port_1->clock = "clk";

        latch_model_input_port_2->dir = IN_PORT;
        latch_model_input_port_2->name = vtr::strdup("clk");
        latch_model_input_port_2->next = nullptr;
        latch_model_input_port_2->size = 1;
        latch_model_input_port_2->min_size = 1;
        latch_model_input_port_2->index = 0;
        latch_model_input_port_2->is_clock = true;

        latch_model.instances = nullptr;

        latch_model.outputs = new t_model_ports;
        latch_model.outputs->dir = OUT_PORT;
        latch_model.outputs->name = vtr::strdup("Q");
        latch_model.outputs->next = nullptr;
        latch_model.outputs->size = 1;
        latch_model.outputs->min_size = 1;
        latch_model.outputs->index = 0;
        latch_model.outputs->is_clock = false;
        latch_model.outputs->clock = "clk";
    }

    //NAMES
    {
        LogicalModelId names_model_id = create_logical_model(MODEL_NAMES);
        VTR_ASSERT_OPT(names_model_id == MODEL_NAMES_ID);
        t_model& names_model = get_model(names_model_id);

        names_model.inputs = new t_model_ports;
        names_model.inputs->dir = IN_PORT;
        names_model.inputs->name = vtr::strdup("in");
        names_model.inputs->next = nullptr;
        names_model.inputs->size = 1;
        names_model.inputs->min_size = 1;
        names_model.inputs->index = 0;
        names_model.inputs->is_clock = false;
        names_model.inputs->combinational_sink_ports = {"out"};

        names_model.instances = nullptr;

        names_model.outputs = new t_model_ports;
        names_model.outputs->dir = OUT_PORT;
        names_model.outputs->name = vtr::strdup("out");
        names_model.outputs->next = nullptr;
        names_model.outputs->size = 1;
        names_model.outputs->min_size = 1;
        names_model.outputs->index = 0;
        names_model.outputs->is_clock = false;
    }

    // Checks to ensure that all library models have been successfully created
    // and the number of library models matches the NUM_MODELS_IN_LIBRARY variable.
    VTR_ASSERT_MSG(all_models().size() == library_models().size(),
                   "The only models that have been created should be the library models");
    VTR_ASSERT_MSG(library_models().size() == NUM_MODELS_IN_LIBRARY,
                   "The number of models in the library must be the expected number");
}

void LogicalModels::free_model_data(t_model& model) {
    free_arch_model_ports(model.inputs);
    free_arch_model_ports(model.outputs);

    std::vector<t_pb_type*>().swap(model.pb_types);

    if (model.instances)
        vtr::free(model.instances);
}

static void free_arch_model_ports(t_model_ports* model_ports) {
    t_model_ports* model_port = model_ports;
    while (model_port) {
        model_port = free_arch_model_port(model_port);
    }
}

static t_model_ports* free_arch_model_port(t_model_ports* model_port) {
    if (!model_port) return nullptr;

    t_model_ports* next_port = model_port->next;

    vtr::free(model_port->name);
    delete model_port;

    return next_port;
}

LogicalModels::~LogicalModels() {
    // Free the data of all models.
    clear_models();
}

LogicalModelId LogicalModels::create_logical_model(const std::string& model_name) {
    VTR_ASSERT_MSG(model_name_to_logical_model_id_.count(model_name) == 0,
                   "A model with the given name already exists");
    // Create the new model.
    t_model new_model;
    new_model.name = model_name;

    // Create the new model's ID
    LogicalModelId new_model_id = LogicalModelId(logical_model_ids_.size());

    // Update the internal state.
    logical_models_.push_back(std::move(new_model));
    logical_model_ids_.push_back(new_model_id);
    model_name_to_logical_model_id_[model_name] = new_model_id;

    return new_model_id;
}

std::string LogicalModels::model_name(LogicalModelId model_id) const {
    VTR_ASSERT_SAFE_MSG(model_id.is_valid(),
                        "Cannot get name of invalid model ID");
    return logical_models_[model_id].name;
}

LogicalModelId LogicalModels::get_model_by_name(std::string model_name) const {
    auto itr = model_name_to_logical_model_id_.find(model_name);
    if (itr == model_name_to_logical_model_id_.end())
        return LogicalModelId::INVALID();
    return itr->second;
}

void LogicalModels::clear_models() {
    // Free the model data of all models.
    for (LogicalModelId model_id : all_models()) {
        free_model_data(logical_models_[model_id]);
    }
    // Clear all data structures.
    logical_model_ids_.clear();
    logical_models_.clear();
    model_name_to_logical_model_id_.clear();
}
