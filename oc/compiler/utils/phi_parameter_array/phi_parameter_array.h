/**
 * Author: Jack Robbins
 *
 * The phi parameter array is used exclusively for phi functions. Phi parameters are themselves edges, where each parameter
 * contains not only a variable but the block from where it came as well
 */

#ifndef PHI_PARAMETER_ARRAY_H 
#define PHI_PARAMETER_ARRAY_H

#include "../three_address_variable.h"
#include "../printing_utilities.h"
#include <stdio.h>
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
	void* block;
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
#define INITIALIZE_NULL_PHI_PARAMETER (phi_parameter_t){NULL, NULL}
#define INITIALIZE_NULL_PHI_PARAMETER_ARRAY (phi_parameter_array_t){NULL, 0, 0}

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
 * Print out the phi parameter array in a stylized way
 */
void print_phi_parameter_array(FILE* fl, phi_parameter_array_t* array, variable_printing_mode_t printing_mode);

/**
 * Deallocate a phi parameter array
 */
void phi_parameter_array_dealloc(phi_parameter_array_t* array);
//================================= Non-Inlined Functions =============================================
//================================= Inlined Utility Functions =========================================
/**
 * Completely delete the phi parameter at the given index. If we are given an index that is
 * too high we just do nothing
 */
static inline void delete_phi_parameter_at_index(phi_parameter_array_t* array, int32_t index){
	/**
	 * Nothing for us to do here
	 */
	if(array->current_index >= index){
		return;
	}

	/**
	 * Starting at the index to delete, we will shift everything
	 * leftward by 1, overwriting each time
	 */
	for(int32_t i = index; i < array->current_index - 1; i++){
		array->parameters[i] = array->parameters[i + 1];
	}

	/**
	 * Finally wipe out the last value and bump the current index down
	 */
	array->parameters[array->current_index] = INITIALIZE_NULL_PHI_PARAMETER;
	(array->current_index)--;
}


/**
 * Remove all phi parameters with the given block. 
 *
 * We should in theory only ever have one phi parameter with a given block per array, but with
 * optimizations and block merging going on we can't always guarantee that. As such, we'll make
 * use of a while-changed strategy here
 */
static inline void remove_phi_parameters_with_block(phi_parameter_array_t* array, void* target_block){
	/**
	 * While-changed loop to delete everything
	 */
	u_int8_t changed = TRUE;
	while(changed == TRUE){
		/**
		 * Assume we found nothing to delete by default
		 * in this given cycle
		 */
		changed = FALSE;

		/**
		 * Spin through all of the phi parameters
		 */
		for(int32_t i = 0; i < array->current_index; i++){
			phi_parameter_t* parameter = &(array->parameters[i]);

			/**
			 * Once we find a match, delete it and get out after
			 * setting the changed flag to true
			 */
			if(parameter->block == target_block){
				delete_phi_parameter_at_index(array, i);
				changed = TRUE;
				break;
			}
		}
	}
}


/**
 * Run throught the given parameter array and replace all references to the "target block" with the replacement
 */
static inline void replace_all_phi_references_with_given_block(phi_parameter_array_t* array, void* target_block, void* replacement){
	for(int32_t i = 0; i < array->current_index; i++){
		phi_parameter_t* parameter = &(array->parameters[i]);

		/**
		 * If the parameter has the target as its block then replace it
		 */
		if(parameter->block == target_block){
			parameter->block = replacement;
		}
	}
}


/**
 * Add a parameter to the given phi parameter array
 */
static inline void add_phi_parameter_to_parameter_array(phi_parameter_array_t* array, phi_parameter_t* parameter){
	/**
	 * Only call out to the resizer if we absolutely need to
	 */
	if(array->current_index == array->max_index){
		phi_parameter_array_resize_for_index(array, array->current_index);
	}

	/**
	 * Store this in the array and bump the current index
	 */
	array->parameters[array->current_index] = *parameter;
	(array->current_index)++;
}

/**
 * Retrieve a phi parameter from the array
 */
static inline phi_parameter_t* get_phi_parameter_at_index(phi_parameter_array_t* array, int32_t index){
	return &(array->parameters[index]);
}
//================================= Inlined Utility Functions =========================================

#endif /* PHI_PARAMETER_ARRAY_H */
