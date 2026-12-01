/**
 * Author: Jack Robbins
 * This file contains implementations for the APIs defined in the header file phi_parameter_array.h
 */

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
