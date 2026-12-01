/**
 * Author: Jack Robbins
 *
 * The phi parameter array is used exclusively for phi functions. Phi parameters are themselves edges, where each parameter
 * contains not only a variable but the block from where it came as well
 */

#ifndef PHI_PARAMETER_ARRAY_H 
#define PHI_PARAMETER_ARRAY_H

#include "../three_address_variable.h"
#include "../basic_block/basic_block.h"
#include <sys/types.h>

/**
 * We'll need two structs - one is the individual parameter itself
 * and the other is the dynamic array of parameters
 */
typedef struct phi_parameter_t phi_parameter_t;
typedef struct phi_parameter_array_t phi_parameter_array_t;

/**
 * Phi parameters contain a variable and a block that represents 
 * where said variable came from
 */
struct phi_parameter_t {
	three_addr_var_t* variable;
	basic_block_t* block;
};


/**
 * A phi parameter array is simply a specialized dynamic array
 */
struct phi_parameter_array_t {
	phi_parameter_t* parameters;
	int32_t current_index;
	int32_t max_index;
};

/**
 * 4 is usually more than enough for most cases
 */
#define DEFAULT_PHI_PARAMETER_ARRAY_SIZE 4

/**
 * Macros that help us initialize NULL versions
 */
#define INITIALIZE_NULL_PHI_PARAMETER {NULL, NULL}
#define INITIALIZE_NULL_PHI_PARAMETER_ARRAY {NULL, 0, 0}

//================================= Non-Inlined Functions =============================================
/**
 * Allocate a phi parameter array using the default size
 */
phi_parameter_array_t phi_parameter_array_alloc();

/**
 * Perform a dynamic resize for the phi parameter array so that the proposed index will fit. In
 * the event that we do need to resize, we will always resize to double the proposed index to cut
 * down on how many of these resizes we must do
 */
void phi_parameter_array_resize_for_index(phi_parameter_array_t* array, int32_t proposed_index);

/**
 * Deallocate a phi parameter array
 */
void phi_parameter_array_dealloc(phi_parameter_array_t* array);
//================================= Non-Inlined Functions =============================================
//================================= Inlined Utility Functions =========================================
/**
 * Add a parameter to the results array. We will be relying on the caller to provide us an accurate result
 * type here. The pointer is generic for this reason, we never need to actually access this memory, just
 * store the pointer
 */
static inline void add_parameter_result_to_results_array(parameter_results_array_t* array, void* result, parameter_result_type_t result_type){
	//Only call out to the resizer if we absolutely need to
	if(array->current_index == array->max_index){
		parameter_results_dynamic_resize_for_index(array, array->current_index);
	}

	/**
	 * Populate our result appropriately based on the given type
	 */
	parameter_result_t* new_result = &(array->parameter_results[array->current_index]);
	switch(result_type){
		case PARAM_RESULT_TYPE_CONST:{
			new_result->result_type = result_type;
			new_result->param_result.constant_result = (three_addr_const_t*)result;
			break;
		}

		case PARAM_RESULT_TYPE_VAR: {
			new_result->result_type = result_type;
			new_result->param_result.variable_result = (three_addr_var_t*)result;
			break;
		}

		case PARAM_RESULT_TYPE_INITIALIZER:  {
			new_result->result_type = result_type;
			new_result->param_result.initializer_result = (three_addr_initializer_t*)result;
			break;
		}
	}

	//Bump the current index
	(array->current_index)++;
}


/**
 * Retrieve a parameter from the array
 *
 * We assume that the user is smart enough to do their own checks here
 */
static inline parameter_result_t* get_result_at_index(parameter_results_array_t* array, int32_t index){
	return &(array->parameter_results[index]);
}
//================================= Inlined Utility Functions =========================================

#endif /* PHI_PARAMETER_ARRAY_H */
