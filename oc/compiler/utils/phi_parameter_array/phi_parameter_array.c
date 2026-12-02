/**
 * Author: Jack Robbins
 * This file contains implementations for the APIs defined in the header file phi_parameter_array.h
 */

#include "../basic_block/basic_block.h"
#include "phi_parameter_array.h"

/**
 * Allocate a phi parameter array using the default size
 */
phi_parameter_array_t phi_parameter_array_alloc(){
	//Stack allocate at first
	phi_parameter_array_t phi_parameters = INITIALIZE_NULL_PHI_PARAMETER_ARRAY;

	/**
	 * Allocate the underlying array and populate the max/current indices
	 */
	phi_parameters.parameters = calloc(sizeof(phi_parameter_t), DEFAULT_PHI_PARAMETER_ARRAY_SIZE);
	phi_parameters.max_index = DEFAULT_PHI_PARAMETER_ARRAY_SIZE;
	phi_parameters.current_index = 0;

	return phi_parameters;
}


/**
 * Perform a dynamic resize for the phi parameter array so that the proposed index will fit. In
 * the event that we do need to resize, we will always resize to double the proposed index to cut
 * down on how many of these resizes we must do
 */
void phi_parameter_array_resize_for_index(phi_parameter_array_t* array, int32_t proposed_index){
	/**
	 * Nothing to do in this case
	 */
	if(array->max_index > proposed_index){
		return;
	}

	/**
	 * Like said above always reallocate to double this size
	 */
	array->max_index = proposed_index * 2;
	array->parameters = realloc(array->parameters, array->max_index * sizeof(phi_parameter_t));
}


/**
 * Remove all phi parameters with the given block. 
 *
 * We should in theory only ever have one phi parameter with a given block per array, but with
 * optimizations and block merging going on we can't always guarantee that. As such, we'll make
 * use of a while-changed strategy here
 */
void remove_phi_parameters_with_block(phi_parameter_array_t* array, void* target_block){
	printf("DELETING .L%d\n", ((basic_block_t*)(target_block))->block_id);

		printf("ARRAY IS: ");
		print_phi_parameter_array(stdout, array, PRINTING_VAR_INLINE);
		printf("\n");

	/**
	 * While-changed loop to delete everything
	 */
	u_int8_t changed = TRUE;
	while(changed == TRUE){
		//printf("HERE\n");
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
 * Print out the phi parameter array in a stylized way
 */
void print_phi_parameter_array(FILE* fl, phi_parameter_array_t* array, variable_printing_mode_t printing_mode){
	fprintf(fl, "(");

	for(int32_t i = 0; i < array->current_index; i++){
		phi_parameter_t* parameter = &(array->parameters[i]);

		/**
		 * We will always print out parameters as [variable, block]
		 */
		fprintf(fl, "[");
		print_variable(fl, parameter->variable, printing_mode);
		fprintf(fl, ", .L%d]", ((basic_block_t*)(parameter->block))->block_id);

		if(i != array->current_index - 1){
			fprintf(fl, ", ");
		}
	}

	fprintf(fl, ")");
}


/**
 * Deallocate a phi parameter array
 */
void phi_parameter_array_dealloc(phi_parameter_array_t* array){
	if(array->parameters == NULL){
		return;
	}

	free(array->parameters);
	array->current_index = 0;
	array->max_index = 0;
}
