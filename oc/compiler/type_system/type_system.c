/**
 * The implementation file for the type_system.h header file
*/

#include "type_system.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
//Link to the symtab for variable storage
#include "../symtab/symtab.h"
#include "../utils/constants.h"


/**
 * Get the full type name from the given type. This will account for
 * mutability printing as well
 *
 * NOTE: we will use a dynamic string internally to allocate the space
 * needed to print this, but we will just return the dynamic string's
 * char* for convenience
 *
 * WARNING: DO NOT USE THIS FOR AST NODES. AST NODES SHOULD USE 
 * get_full_type_name_from_ast_node ONLY!
 */
static char* get_full_type_name_from_type(generic_type_t* type){
	dynamic_string_t full_name = dynamic_string_alloc();

	//If this is mutable take the mut prefix on
	if(type->mutability == MUTABLE){
		dynamic_string_concatenate(&full_name, "mut ");
	}

	dynamic_string_concatenate(&full_name, type->type_name.string);
	return full_name.string;
}


/**
 * Is this a stack memory region variable or not? Stack memory
 * regions or memory chunks are: arrays, structs and unions
 */
u_int8_t is_memory_region(generic_type_t* type){
	switch(type->type_class){
		case TYPE_CLASS_ARRAY:
		case TYPE_CLASS_STRUCT:
		case TYPE_CLASS_UNION:
		case TYPE_CLASS_ELABORATIVE:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Does this type represent a memory address?
 */
u_int8_t is_memory_address_type(generic_type_t* type){
	switch(type->type_class){
		case TYPE_CLASS_POINTER:
		case TYPE_CLASS_ARRAY:
		case TYPE_CLASS_STRUCT:
		case TYPE_CLASS_UNION:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Convert the raw type size into the nubmer of bytes that it has
 */
static inline u_int32_t convert_type_size_to_bytes(variable_size_t size){
	switch(size) {
		case BYTE:
			return 1;

		case WORD:
			return 2;

		case DOUBLE_WORD:
			return 4;

		case QUAD_WORD:
			return 8;

		case DOUBLE_QUAD_WORD:
			return 16;

		case SINGLE_PRECISION:
			return 4;

		case DOUBLE_PRECISION:
			return 8;

		default:
			return 8;
	}
}


/**
 * What is the value that this needs to be aligned by?
 *
 * For arrays -> we align so that the base address is a multiple of the member type
 * For structs -> we align so that the base address is a multiple of the largest
 * member
 */
generic_type_t* get_base_alignment_type(generic_type_t* type){
	switch(type->type_class){
		//However for an array, we need to find the size of the member type
		case TYPE_CLASS_ARRAY:
			//Recursively get the size of the member type
			return get_base_alignment_type(type->internal_types.member_type);

		//A struct it's the largest member size
		case TYPE_CLASS_STRUCT:
			return get_base_alignment_type(type->internal_values.largest_member_type);

		//For a union, we need to figure out the alignment type for the largest member type in the union
		case TYPE_CLASS_UNION:
			return get_base_alignment_type(type->internal_values.largest_member_type);

		//Goes based on the elaborated type
		case TYPE_CLASS_ELABORATIVE:
			return get_base_alignment_type(type->internal_types.elaborates);

		//By default just give the size back
		default:
			return type;
	}
}


/**
 * Get the base alignment size for an elaborative param. This has special rules around
 * structs/unions for memory copying and for arrays
 *
 * This alignment is specifically where the very first real element after the paramcount
 * is stored. The individual elements inbetween(say all chars) will often have different
 * per element alignments than this
 */
int64_t get_alignment_size_for_elaborative_param(generic_type_t* elaborative_type){
	//Extract what we're elaborating
	generic_type_t* type_being_elaborated = elaborative_type->internal_types.elaborates;

	//Now handle special cases based on that
	switch(type_being_elaborated->type_class){
		/**
		 * To enable aligned copying, all structs and unions for elaborative params are
		 * aligned to 16 byte boundaries
		 */
		case TYPE_CLASS_STRUCT:
		case TYPE_CLASS_UNION:
			return 16;

		/**
		 * For arrays, we always pass by pointer so in reality we always
		 * have 8 bytes to align by here
		 */
		case TYPE_CLASS_ARRAY:
			return 8;

		default:
			return get_base_alignment_type(type_being_elaborated)->type_size;
	}
}


/**
 * Get the alignment that will be used in the .data section for
 * a global variable. For basic types, their type size is simply used.
 * For all non_basic types, their alignment is rounded down to the nearest
 * whole power of 2(for example, 48 would become 32 aligned, etc.)
 *
 * 00010011011
 */
u_int32_t get_data_section_alignment(generic_type_t* type){
	//For any non-basic type, we will need to use 
	//the nearest power of 2 as the alignment
	if(type->type_class != TYPE_CLASS_BASIC){
		if(type->type_size < 4){
			return 2;
		}

		if(type->type_size < 8){
			return 4;
		}

		//If the type size is 16 or less(small arrays/structs), then
		//we just use that
		if(type->type_size < 16){
			return 8;
		}

		//Anything less than 32 align by 16
		if(type->type_size < 32){
			return 16;
		}

		//Other than this, we'll just align by 32 as other alignments may get too large
		return 32;
	}

	//Otherwise, we just return the type size
	return type->type_size;
}


/**
 * Get the referenced type regardless of how many indirection levels there are
 */
generic_type_t* get_referenced_type(generic_type_t* starting_type, u_int16_t indirection_level){
	//Here's the current type that we have. Initially it is the start type
	generic_type_t* current_type = starting_type;

	//We need to repeat this process for however many indirections that we have
	for(u_int16_t i = 0; i < indirection_level; i++){
		switch (current_type->type_class) {
			//This is really all we should have here
			case TYPE_CLASS_ARRAY:
				current_type = current_type->internal_types.member_type;
				break;
			case TYPE_CLASS_POINTER:
				current_type = current_type->internal_types.points_to;
				break;
			//Nothing for us here
			default:
				break;
		}
	}

	//Give back the current type
	return current_type;
}


/**
 * Is the given type memory movement appropriate
 */
u_int8_t is_type_address_calculation_compatible(generic_type_t* type){
	//The basic type token for later
	ollie_token_t basic_type;

	//Arrays and pointers are fine
	switch(type->type_class){
		//These are all essentially pointers
		case TYPE_CLASS_ARRAY:
		case TYPE_CLASS_POINTER:
		case TYPE_CLASS_STRUCT:
		case TYPE_CLASS_UNION:
			return TRUE;

		//Some more exploration needed here
		case TYPE_CLASS_BASIC:
			//Extract this
			basic_type = type->basic_type_token;
		
			//We're allowed to see 64 bit types here
			if(basic_type == U64 || basic_type == I64){
				return TRUE;
			}

			//Otherwise fail out
			return FALSE;

		//Default is a no
		default:
			return FALSE;
	}
}


/**
 * Is this type valid for memory addressing. Specifically, can this
 * be used as the index to an array
 */
u_int8_t is_type_valid_for_memory_addressing(generic_type_t* type){
	//First we dealias just to make sure
	type = dealias_type(type);

	//The basic type token
	ollie_token_t basic_type_token;

	//Switch based on the type to determine
	switch(type->type_class){
		case TYPE_CLASS_ARRAY:
		case TYPE_CLASS_STRUCT:
		case TYPE_CLASS_POINTER:
			return FALSE;
		case TYPE_CLASS_ENUMERATED:
			return TRUE;
		case TYPE_CLASS_BASIC:
			//Grab this out
			basic_type_token = type->basic_type_token;

			//We just can't see floats or void here
			if(basic_type_token == VOID || basic_type_token == F32
				|| basic_type_token == F64){
				return FALSE;
			}

			//Otherwise we're good
			return TRUE;

		//By default we can't
		default:
			return FALSE;
	}
}


/**
 * Is the type valid to be used in a conditional?
 */
u_int8_t is_type_valid_for_conditional(generic_type_t* type){
	//Ensure it's not aliased
	type = dealias_type(type);

	//Switch based on the type to determine this
	switch(type->type_class){
		case TYPE_CLASS_UNION:
		case TYPE_CLASS_ARRAY:
		case TYPE_CLASS_STRUCT:
			return FALSE;
		case TYPE_CLASS_POINTER:
			return TRUE;
		case TYPE_CLASS_ENUMERATED:
			return TRUE;
		case TYPE_CLASS_BASIC:
			//If it's void, then we can't have it. Otherwise
			//it's fine
			if(type->basic_type_token == VOID){
				return FALSE;;
			}

			//Otherwise it's true
			return TRUE;

		default:
			return FALSE;
	}
}


/**
 * Is a type conversion needed between these two types?
 */
u_int8_t is_converting_move_required(generic_type_t* destination_type, generic_type_t* source_type){
	//The maximum that any of these can ever be is 8
	u_int32_t destination_size = destination_type->type_size <= 8 ? destination_type->type_size : 8;
	u_int32_t source_size = source_type->type_size <= 8 ? source_type->type_size : 8;

	//If the destination is larger than the source, we must convert
	if(destination_size > source_size){
		return TRUE;
	}

	//Just because they are the same size does not mean that a converting move isn't required, though. We
	//may also be trying to convert from general purpose to SSE or vice versa
	if(destination_type->type_class == TYPE_CLASS_BASIC && source_type->type_class == TYPE_CLASS_BASIC){
		switch(destination_type->basic_type_token){
			//Destination is SSE, so is the source?
			case F32:
			case F64:
				//Go based on what the source is
				switch(source_type->basic_type_token){
					//Source is also a floating point value, so we're fine
					case F32:
					case F64:
						return FALSE;

					//Otherwise it isn't, so we'll need to convert
					default:
						return TRUE;
				}

				break;
				
			//Destination is not a floating point value
			default:
				//Go based on what the source is
				switch(source_type->basic_type_token){
					//Source is a float value, so we need to convert
					case F32:
					case F64:
						return TRUE;

					//Otherwise it's not, so nothing is needed
					default:
						return FALSE;
				}

				break;
		}
	}

	//If we made it all the way down here then we're fine
	return FALSE;
}


/**
 * Are two function signatures literally 100% identical? This is mainly used for assignability 
 * and helping with overloads. There is another rule that will determine if they are equivalent
 * enough to be considered the same, but this is the strictest rule
 */
u_int8_t function_signatures_identical(generic_type_t* a, generic_type_t* b){
	return (strcmp(a->type_name.string, b->type_name.string) == 0) ? TRUE : FALSE;
}


/**
 * Two struct types being identical means that every member is the same and in the same
 * spot overall, and they have the same size
 */
static u_int8_t struct_types_identical(generic_type_t* struct_a, generic_type_t* struct_b){
	//May not both be structs so account for that
	if(struct_a->type_class != struct_b->type_class){
		return FAILURE;
	}

	if(struct_a->type_size != struct_b->type_size){
		return FAILURE;
	}

	//Get both member lists
	dynamic_array_t* struct_a_members = &(struct_a->internal_types.struct_table);
	dynamic_array_t* struct_b_members = &(struct_b->internal_types.struct_table);

	//Differnt sizes means no
	if(struct_a_members->current_index != struct_b_members->current_index){
		return FAILURE;
	}

	for(int32_t i = 0; i < struct_a_members->current_index; i++){
		symtab_variable_record_t* a_member = dynamic_array_get_at(struct_a_members, i);
		symtab_variable_record_t* b_member = dynamic_array_get_at(struct_b_members, i);

		//Fail out if different
		if(a_member != b_member){
			return FAILURE;
		}
	}

	//Otherwise if we made it here we're good
	return SUCCESS;
}


/**
 * Two union types being identical means that every member is the same and in the same
 * spot overall, and they have the same size
 */
static u_int8_t union_types_identical(generic_type_t* union_a, generic_type_t* union_b){
	//May not both be unions so account for that
	if(union_a->type_class != union_b->type_class){
		return FAILURE;
	}

	if(union_a->type_size != union_b->type_size){
		return FAILURE;
	}

	//Get both member lists
	dynamic_array_t* union_a_members = &(union_a->internal_types.union_table);
	dynamic_array_t* union_b_members = &(union_b->internal_types.union_table);

	//Differnt sizes means no
	if(union_a_members->current_index != union_b_members->current_index){
		return FAILURE;
	}

	for(int32_t i = 0; i < union_a_members->current_index; i++){
		symtab_variable_record_t* a_member = dynamic_array_get_at(union_a_members, i);
		symtab_variable_record_t* b_member = dynamic_array_get_at(union_b_members, i);

		//Fail out if different
		if(a_member != b_member){
			return FAILURE;
		}
	}

	//Otherwise if we made it here we're good
	return SUCCESS;
}


/**
 * Two enum types being identical means that every member is the same and in the same
 * spot overall, and they have the same size
 */
static u_int8_t enum_types_identical(generic_type_t* enum_a, generic_type_t* enum_b){
	//May not both be enums so account for that
	if(enum_a->type_class != enum_b->type_class){
		return FAILURE;
	}

	if(enum_a->type_size != enum_b->type_size){
		return FAILURE;
	}

	//Different internals means it's bad
	if(enum_a->internal_values.enum_integer_type != enum_b->internal_values.enum_integer_type){
		return FAILURE;
	}

	//Get both member lists
	dynamic_array_t* enum_a_members = &(enum_a->internal_types.enumeration_table);
	dynamic_array_t* enum_b_members = &(enum_b->internal_types.enumeration_table);

	//Differnt sizes means no
	if(enum_a_members->current_index != enum_b_members->current_index){
		return FAILURE;
	}

	for(int32_t i = 0; i < enum_a_members->current_index; i++){
		symtab_variable_record_t* a_member = dynamic_array_get_at(enum_a_members, i);
		symtab_variable_record_t* b_member = dynamic_array_get_at(enum_b_members, i);

		//Fail out if different
		if(a_member != b_member){
			return FAILURE;
		}
	}

	//Otherwise if we made it here we're good
	return SUCCESS;
}


/**
 * Are function signatures equivalent? This is used when we may not have
 * an exact match but a close enough match will do just fine for us. Equivalent
 * functions can differ in there visibility(public/private) and inlined status.
 * Everything else must be the exact same
 */
u_int8_t function_signatures_equivalent(generic_type_t* a, generic_type_t* b){
	//Extract for convenience
	function_type_t* a_function_type = a->internal_types.function_type;
	function_type_t* b_function_type = b->internal_types.function_type;

	//Error raising must be the same
	if(a_function_type->raises_errors != b_function_type->raises_errors){
		return FALSE;
	}

	//Fail out for this as well
	if(a_function_type->function_parameters.current_index != b_function_type->function_parameters.current_index){
		return FALSE;
	}

	//Verify that all parameters are identical
	for(int32_t i = 0; i < a_function_type->function_parameters.current_index; i++){
		generic_type_t* a_param = dynamic_array_get_at(&(a_function_type->function_parameters), i);
		generic_type_t* b_param = dynamic_array_get_at(&(b_function_type->function_parameters), i);

		if(types_identical(a_param, b_param) == FALSE){
			return FALSE;
		}
	}

	//Verify that we have the same return type
	if(types_identical(a_function_type->return_type, b_function_type->return_type) == FALSE){
		return FALSE;
	}

	//Error checking - order does not matter here
	if(a_function_type->raises_errors){
		//Different length error lists means that this cannot possibly work
		if(a_function_type->potential_errors.current_index != b_function_type->potential_errors.current_index){
			return FALSE;
		}

		/**
		 * Otherwise they're the smae length, so loop through both lists and verify that every value
		 * that's in one list is also in the other
		 */
		for(int32_t i = 0; i < a_function_type->potential_errors.current_index; i++){
			generic_type_t* a_error = dynamic_array_get_at(&(a_function_type->potential_errors), i);
			u_int8_t found_a_error = FALSE;

			//Verify that we can find this error in b as well
			for(int32_t j = 0; j < b_function_type->potential_errors.current_index; j++){
				generic_type_t* b_error = dynamic_array_get_at(&(b_function_type->potential_errors), j);

				if(types_identical(b_error, a_error) == TRUE){
					found_a_error = TRUE;
					break;
				}
			}

			//Never found it so this is not equivalent
			if(found_a_error == FALSE){
				return FALSE;
			}
		}
	}

	return TRUE;
}


/**
 * Are two types identical ignoring their mutability? We use this specifically for our inlining
 * rule on parameter types that are not arrays and pointers because the mutability is not a big enough
 * difference to matter
 */
static inline u_int8_t types_identical_ignore_mutability(generic_type_t* a, generic_type_t* b){
	//Let's first dealias both types
	generic_type_t* true_type_a = dealias_type(a);
	generic_type_t* true_type_b = dealias_type(b);

	//Unequal type classes is an automatic false
	if(true_type_a->type_class != true_type_b->type_class){
		return FALSE;
	}

	//Special rules based on type class
	switch(true_type_a->type_class){
		/**
		 * Function signatures are a different story
		 */
		case TYPE_CLASS_FUNCTION_SIGNATURE:
			return function_signatures_equivalent(a, b);

		case TYPE_CLASS_STRUCT:
			return struct_types_identical(a, b);

		case TYPE_CLASS_UNION:
			return union_types_identical(a, b);

		case TYPE_CLASS_ENUMERATED:
			return enum_types_identical(a, b);

		/**
		 * Really should not be in here for arrays/pointers, redirect
		 * to the real helper
		 */
		case TYPE_CLASS_POINTER:
		case TYPE_CLASS_ARRAY:
			return types_identical(a, b);

		/**
		 * For basic types we can just go by the basic type token
		 */
		case TYPE_CLASS_BASIC:
			return a->basic_type_token == b->basic_type_token ? TRUE : FALSE;

		//Anything else is an auto-no
		default:
			return FALSE;
	}
}


/**
 * Are these two functions different enough to actually overload? Remember that in order to actually
 * overload a function, we need to have *at least one parameter in one spot be of a different type*
 *
 * No other differences will be considered. Return type and error raising *DO NOT COUNT*
 */
u_int8_t do_function_signatures_differ_enough_to_overload(generic_type_t* a, generic_type_t* b){
	//Extract for convenience
	function_type_t* a_function_type = a->internal_types.function_type;
	function_type_t* b_function_type = b->internal_types.function_type;

	//Easy - different list length means they can't be the same
	if(a_function_type->function_parameters.current_index != b_function_type->function_parameters.current_index){
		return TRUE;
	}

	//Verify that all parameters are identical
	for(int32_t i = 0; i < a_function_type->function_parameters.current_index; i++){
		generic_type_t* a_param = dynamic_array_get_at(&(a_function_type->function_parameters), i);
		generic_type_t* b_param = dynamic_array_get_at(&(b_function_type->function_parameters), i);

		//There are special comparison rules based on type
		u_int8_t result = FALSE;
		switch(a_param->type_class){
			/**
			 * For array and pointer types, mutability actually is enough
			 * to determine a difference because these are passed by reference
			 * and a mutable one could result in outside mutation/side effects
			 */
			case TYPE_CLASS_POINTER:
			case TYPE_CLASS_ARRAY:
				result = types_identical(a_param, b_param);
				break;

			/**
			 * Everything else is not though, so we need to
			 * use a special rule that ignores all mutability
			 */
			default:
				result = types_identical_ignore_mutability(a_param, b_param);
				break;
		}

		/**
		 * If we have at least one mismatch then we can overload just fine
		 */
		if(result == FALSE){
			return TRUE;
		}
	}

	/**
	 * If we got here then all parameters are the exact same, this cannot be used to overload something
	 * so we will fail out
	 */
	return FALSE;
}


/**
 * Can two types be assigned to one another? This rule will perform implicit conversions
 * if need be to make types assignable. We are always assigning source to destination. Widening
 * type conversions will be applied to source if need be. We cannot apply widening type conversions
 * to destination
 *
 * In general, the destination type always wins. This function is just a one-stop-shop for all validations
 * regarding assignments from one type to another
 *
 * CASES:
 * 1.) Construct Types: construct types must be the exact same in order to assign one from the other
 * 2.) Enumerated Types: Internally, enums are just u8's. As such, if the destination is an enumerated type, we
 * can assign other enums of the same type and integers
 * 3.) Array Types: You can never assign to an array type, this is always false
 * 4.) Pointer Types: Pointers can be assigned values of type U64.
 * 					  Void pointers can be assigned to anything
 * 					  Any other pointer can be assigned a void pointer
 * 					  Beyond this, the "pointing_to" types have to match when dealiased
 * 5.) Basic Types: See the area below for these rules, there are many
 * 		Floating point: floating points can be assigned to integer types so long as the sizes are compatible
 * 		and vice versa. All of the internal conversion logic will happen in the instruction selector
 */
generic_type_t* types_assignable(generic_type_t* destination_type, generic_type_t* source_type){
	//Always dealias these to be sure
	source_type = dealias_type(source_type);
	destination_type = dealias_type(destination_type);

	//Predeclare these for now
	ollie_token_t source_basic_type;
	ollie_token_t dest_basic_type;
	u_int32_t source_size_bytes;
	u_int32_t dest_size_bytes;

	//The true source type. We will use this to avoid having
	//if statements everywhere. In most cases, the true source is
	//just the source. Only in special cases(like if the source
	//is a reference) will that be changed
	generic_type_t* true_source_type = source_type;

	switch(destination_type->type_class){
		/**
		 * This is a simpler case - constructs can only be assigned
		 * if they're the exact same. We do not need to worry about
		 * mutability here because struct assignment is always a copy,
		 * so the destination won't be the same as the source anyway
		 */
		case TYPE_CLASS_STRUCT:
			return struct_types_identical(destination_type, source_type) == TRUE ? destination_type : NULL;

		/**
		 * The same goes for a union type. They are assignable if they are the exact same. Mutability
		 * also does not matter because this is always a direct copy
		 */
		case TYPE_CLASS_UNION:
			return union_types_identical(destination_type, source_type) == TRUE ? destination_type : NULL;

		/**
		 * A function signature type is a very special case in terms of assignability
		 */
		case TYPE_CLASS_FUNCTION_SIGNATURE:
			//If this is not also a function signature, then we're done here
			if(true_source_type->type_class != TYPE_CLASS_FUNCTION_SIGNATURE){
				return NULL;
			}

			//Are the signatures identical or not?
			return function_signatures_identical(destination_type, true_source_type) == TRUE ? destination_type : NULL;
			
		//Enum's can internally be any unsigned integer
		case TYPE_CLASS_ENUMERATED:
			//Go based on what the source it
			switch(true_source_type->type_class){
				case TYPE_CLASS_ENUMERATED:
					return enum_types_identical(destination_type, true_source_type) == TRUE ? destination_type : NULL;

				//If we have a basic type, we can just compare it with the enum's internal int
				case TYPE_CLASS_BASIC:
					switch(true_source_type->basic_type_token){
						//These are all bad
						case F32:
						case F64:
						case VOID:
							return NULL;
						default:
							return types_assignable(destination_type->internal_values.enum_integer_type, true_source_type);
					}

				//Anything else is bad
				default:
					return NULL;
			}

		/**
		 * Arrays are not assignable in a general sense but we do support assigning inside of this
		 * rule in case we're doing casting, passing a parameter, etc.. The parser guards all
		 * attempts to do any kind of naive reassignment which we do not allow
		 */
		case TYPE_CLASS_ARRAY:
			//Go based on the source type
			switch(true_source_type->type_class){
				case TYPE_CLASS_POINTER:
					/** 
					 * This is invalid - we cannot take an immutable pointer 
					 * and then assign it over to a mutable pointer, because
					 * that would allow mutation of the underlying value
					 */
					if(destination_type->mutability == MUTABLE){
						if(true_source_type->mutability != MUTABLE){
							return NULL;
						}
					}

					/**
					 * If the memory layout type of the source and destination are different, then we cannot
					 * assign them to eachother because if we were eventually to go and do memory access
					 * using the [] operator, we would produce entirely different assembly code. Using
					 * non-contiguous access on a contiguous region is almost certain to cause segfaults
					 */
					if(destination_type->memory_layout_type != true_source_type->memory_layout_type){
						return NULL;
					}

					/**
					 * If we have pointers/pointers that have different underlying sizes, that is invalid. When we go to dereference the larger
					 * pointer, we are now either reading into/corrupting other memory. For this reason, pointers must point to 
					 * memory regions of the same size
					 */
					source_size_bytes = convert_type_size_to_bytes(get_type_size(true_source_type->internal_types.points_to));
					dest_size_bytes = convert_type_size_to_bytes(get_type_size(destination_type->internal_types.member_type));

					if(dest_size_bytes != source_size_bytes){
						return NULL;
					}

					/**
					 * No recursively check the nested types here to see if we are fully set
					 */
					if(types_assignable(destination_type->internal_types.member_type, true_source_type->internal_types.points_to) == NULL){
						return NULL;
					}

					//If we survived to down here then return the dest type
					return destination_type;

				case TYPE_CLASS_ARRAY:
					/** 
					 * This is invalid - we cannot take an immutable pointer 
					 * and then assign it over to a mutable pointer, because
					 * that would allow mutation of the underlying value
					 */
					if(destination_type->mutability == MUTABLE){
						if(true_source_type->mutability != MUTABLE){
							return NULL;
						}
					}

					/**
					 * If the memory layout type of the source and destination are different, then we cannot
					 * assign them to eachother because if we were eventually to go and do memory access
					 * using the [] operator, we would produce entirely different assembly code. Using
					 * non-contiguous access on a contiguous region is almost certain to cause segfaults
					 */
					if(destination_type->memory_layout_type != true_source_type->memory_layout_type){
						return NULL;
					}

					/**
					 * If we have pointers/pointers that have different underlying sizes, that is invalid. When we go to dereference the larger
					 * pointer, we are now either reading into/corrupting other memory. For this reason, pointers must point to 
					 * memory regions of the same size
					 */
					source_size_bytes = convert_type_size_to_bytes(get_type_size(true_source_type->internal_types.member_type));
					dest_size_bytes = convert_type_size_to_bytes(get_type_size(destination_type->internal_types.member_type));

					if(dest_size_bytes != source_size_bytes){
						return NULL;
					}

					/**
					 * These need to be an *exact* match here because whenever we go to index in, if we say have a multidimensional
					 * array, we need to know what the rowcount is to get a proper offset calculation
					 */
					if(destination_type->internal_values.num_members != true_source_type->internal_values.num_members){
						return NULL;
					}
					
					/**
					 * No recursively check the nested types here to see if we are fully set
					 */
					if(types_assignable(destination_type->internal_types.member_type, true_source_type->internal_types.member_type) == NULL){
						return NULL;
					}

					//If we survived to down here then return the dest type
					return destination_type;

				//Everything else we won't even bother with
				default:
					return NULL;
			}

		case TYPE_CLASS_POINTER:
			switch(true_source_type->type_class){
				//We can assign any integer type to a pointer
				case TYPE_CLASS_BASIC:
					//Anything besides float and void work
					switch(true_source_type->basic_type_token){
						case F32:
						case F64:
						case VOID:
							return NULL;
						default:
							return destination_type;
					}


				/**
				 * Pointer to array assignability:
				 *
				 * We need to allow things like this to happen:
				 *
				 * 	i32* = i32[](single dimensional array decay to pointer). The reason why? These would
				 * 	both lead to contiguous memory access if we ended up dereferencing them
				 *
				 * 
				 *  However, something like this;
				 *  	i32**  = i32[][]
				 *  		 or
				 *  	i32*[] = i32[][]
				 *
				 *  Needs to be smacked down. These are not the same at all. The left hand side is a non-contiguous
				 *  memory type. It means that if we had to access it using the [] operation, we'd need to do a dereference implicitly. If
				 *  we were to do the [] operation on the regular flat array, then we would just need to calculate an address offset
				 *
				 */
				case TYPE_CLASS_ARRAY:
					/** 
					 * This is invalid - we cannot take an immutable pointer 
					 * and then assign it over to a mutable pointer, because
					 * that would allow mutation of the underlying value
					 */
					if(destination_type->mutability == MUTABLE){
						if(true_source_type->mutability != MUTABLE){
							return NULL;
						}
					}

					/**
					 * If the memory layout type of the source and destination are different, then we cannot
					 * assign them to eachother because if we were eventually to go and do memory access
					 * using the [] operator, we would produce entirely different assembly code. Using
					 * non-contiguous access on a contiguous region is almost certain to cause segfaults
					 */
					if(destination_type->memory_layout_type != true_source_type->memory_layout_type){
						return NULL;
					}

					/**
					 * If we have pointers that have different underlying sizes, that is invalid. When we go to dereference the larger
					 * pointer, we are now either reading into/corrupting other memory. For this reason, pointers must point to 
					 * memory regions of the same size
					 */
					source_size_bytes = convert_type_size_to_bytes(get_type_size(true_source_type->internal_types.member_type));
					dest_size_bytes = convert_type_size_to_bytes(get_type_size(destination_type->internal_types.points_to));

					if(dest_size_bytes != source_size_bytes){
						return NULL;
					}

					//If this works, return the destination type
					if(types_assignable(destination_type->internal_types.points_to, true_source_type->internal_types.member_type) != NULL){
						return destination_type;
					}
					
					return NULL;
		
				case TYPE_CLASS_POINTER:
					/** 
					 * This is invalid - we cannot take an immutable pointer
					 * and then assign it over to a mutable pointer, because
					 * that would allow mutation of the underlying value
					 */
					if(destination_type->mutability == MUTABLE){
						if(true_source_type->mutability != MUTABLE){
							return NULL;
						}
					}

					//If this itself is a void pointer, then we're good
					if(true_source_type->internal_values.is_void_pointer == TRUE){
						return destination_type;

					//This is also fine, we just give the destination type back
					} else if(destination_type->internal_values.is_void_pointer == TRUE){
						return destination_type;

					//Let's see if what they point to is the exact same
					} else {
						/**
						 * If the memory layout type of the source and destination are different, then we cannot
						 * assign them to eachother because if we were eventually to go and do memory access
						 * using the [] operator, we would produce entirely different assembly code. Using
						 * non-contiguous access on a contiguous region is almost certain to cause segfaults
						 */
						if(destination_type->memory_layout_type != true_source_type->memory_layout_type){
							return NULL;
						}

						/**
						 * If we have pointers that have different underlying sizes, that is invalid. When we go to dereference the larger
						 * pointer, we are now either reading into/corrupting other memory. For this reason, pointers must point to 
						 * memory regions of the same physical size
						 */
						source_size_bytes = convert_type_size_to_bytes(get_type_size(true_source_type->internal_types.points_to));
						dest_size_bytes = convert_type_size_to_bytes(get_type_size(destination_type->internal_types.points_to));

						if(dest_size_bytes != source_size_bytes){
							return NULL;
						}

						//If this works, return the destination type
						if(types_assignable(destination_type->internal_types.points_to, true_source_type->internal_types.points_to) != NULL){
							return destination_type;
						}

						return NULL;
					}

				//Otherwise it's bad here
				default:
					return NULL;
			}
	
		/**
		 * Basic types are the most interesting variety because we may need to coerce these values
		 * according to what the destination type is
		 *
		 * For basic types, since we will always be copying register to register, the mutability
		 * here is irrelevant
		 */
		case TYPE_CLASS_BASIC:
			//Extract the destination's basic type
			dest_basic_type = destination_type->basic_type_token;

			//Null can never be assigned to anything
			if(dest_basic_type == VOID){
				return NULL;
			}

			/**
			 * Once we get to this point, we know that we have something
			 * in this set for destination type: F64,F32, U64, I64, U32, I32, U16, I16, U8, I8, Char
			 * From here, we'll go based on the type size of the source type *if* the source
			 * type is also a basic type.
			 */
			switch(true_source_type->type_class){
				//Special exception - the source type is an enum. These are good to be used with ints
				case TYPE_CLASS_ENUMERATED:
					return destination_type;

				/**
				 * For basic types, so long as the source is not physically larger than the
				 * destination, ollie allows us to assign it. This is also true for going from
				 * floats to ints or ints to floats, but this will generate internal conversion
				 * logic
				 */
				case TYPE_CLASS_BASIC: {
					/**
					 * Once we get here, we know that the source type is a basic type. We now
					 * need to check that it's not a void
					 */
					source_basic_type = true_source_type->basic_type_token;

					//You can never assign from VOID
					if(source_basic_type == VOID){
						return NULL;
					}

					if(true_source_type->type_size <= destination_type->type_size){
						return destination_type;
					} else {
						return NULL;
					}
				}

				/**
				 * We can assign pointers to integers so long as they're big enough
				 */
				case TYPE_CLASS_POINTER: {
					if(true_source_type->type_size <= destination_type->type_size){
						return destination_type;
					} else {
						return NULL;
					}
				}
					
				//Anything else we return NULL
				default: {
					return NULL;
				}
			}

			//Keep the compiler happy - we should never get here
			return NULL;

		//Error types are never assignable
		case TYPE_CLASS_ERROR:
			return NULL;

		//Same for elaborative types
		case TYPE_CLASS_ELABORATIVE:
			return NULL;

		//Should be impossible to hit this
		default:
			printf("Fatal internal compiler error. Unrecognized type detetected inside of types_assignable\n");
			exit(1);
	}
}


/**
 * Are we able to assign a constant of "source_type" to something on "destination_type"? Returns
 * NULL if we can't. Constants have unique rules around truncation which is why we do this
 */
generic_type_t* types_assignable_constant(generic_type_t* destination_type, generic_type_t* constant_source_type){
	switch(destination_type->type_class){
		/**
		 * Enums are able to be assigned integer values just fine, so
		 * long as those integer values are compatible 
		 */
		case TYPE_CLASS_ENUMERATED:
			switch(constant_source_type->basic_type_token){
				//These are all bad
				case F32:
				case F64:
				case F128:
				case VOID:
					return NULL;
				default:
					return types_assignable_constant(destination_type->internal_values.enum_integer_type, constant_source_type);
			}

		/**
		 * Pointers can have constants assigned to them so long as they
		 * are integer constants
		 */
		case TYPE_CLASS_POINTER:
			switch(constant_source_type->basic_type_token){
				case F32:
				case F64:
				case F128:
				case VOID:
					return NULL;
				default:
					return destination_type;
			}
	
		/**
		 * For basic constant types, we are very loose with how our assignments
		 * work. In essence, constants may be assigned to other constants so
		 * long as we can reasonably coerce them
		 */
		case TYPE_CLASS_BASIC:
			//You can never assign to a void
			if(destination_type->basic_type_token == VOID){
				return NULL;
			}

			/**
			 * Case 1: if the destination is larger than we can *always* coerce
			 */
			if(destination_type->type_size >= constant_source_type->type_size){
				return destination_type;

			/**
			 * Case 2: if the destination is smaller, then if we have int-to-int
			 * we can coerce. If however we have a floating point number then
			 * we cannot
			 */
			} else {
				//Cannot coerce from a larger thing into a float
				if(destination_type->basic_type_token == F32 || destination_type->basic_type_token == F64){
					return NULL;
				}

				//Cannot coerce from a float into a smaller thing
				if(constant_source_type->basic_type_token == F32 || constant_source_type->basic_type_token == F64){
					return NULL;
				}

				//Otherwise we're fine
				return destination_type;
			}

		/**
		 * Every other kind of destination type(arrays, structs, etc), may never have a constant assigned
		 * to it
		 */
		default:
			return NULL;
	}
}


/**
 * Are two pointer types compatible? We use the same logic as types assignable does except we completely ignore the mutability
 */
static generic_type_t* pointer_types_compatible_ignore_mutability(generic_type_t* pointer_a, generic_type_t* pointer_b){
	//If a is a void pointer then just give back whatever b is
	if(pointer_a->internal_values.is_void_pointer == TRUE){
		return pointer_b;
	}

	//If b is a void pointer then just give back whatever a is
	if(pointer_b->internal_values.is_void_pointer == TRUE){
		return pointer_b;
	}


	/**
	 * If the memory layout type of the source and destination are different, then we cannot
	 * assign them to eachother because if we were eventually to go and do memory access
	 * using the [] operator, we would produce entirely different assembly code. Using
	 * non-contiguous access on a contiguous region is almost certain to cause segfaults
	 */
	if(pointer_a->memory_layout_type != pointer_b->memory_layout_type){
		return NULL;
	}

	/**
	 * If we have pointers that have different underlying sizes, that is invalid. When we go to dereference the larger
	 * pointer, we are now either reading into/corrupting other memory. For this reason, pointers must point to 
	 * memory regions of the same physical size
	 */
	u_int32_t type_a_size_bytes = convert_type_size_to_bytes(get_type_size(pointer_a->internal_types.points_to));
	u_int32_t type_b_size_bytes = convert_type_size_to_bytes(get_type_size(pointer_b->internal_types.points_to));

	if(type_a_size_bytes != type_b_size_bytes){
		return NULL;
	}

	//Now let's get what they both point tp
	generic_type_t* type_a_points_to = pointer_a->internal_types.points_to; 
	generic_type_t* type_b_points_to = pointer_b->internal_types.points_to; 

	if(type_a_points_to->type_class == TYPE_CLASS_POINTER || type_b_points_to->type_class == TYPE_CLASS_POINTER){
		return pointer_types_compatible_ignore_mutability(type_a_points_to, type_b_points_to);
	} else {
		//If this works, return the destination type
		if(types_assignable(type_a_points_to, type_b_points_to) != NULL){
			return pointer_a;
		}
	}

	return NULL;
}


/**
 * Are two types *exactly* equal or not? This will account for type aliasing as well
 *
 * NOTE: this will also factor in mutability differences, which is not desirable for a lot of
 * our use cases
 */
u_int8_t types_identical(generic_type_t* a, generic_type_t* b){
	//Let's first dealias both types
	generic_type_t* true_type_a = dealias_type(a);
	generic_type_t* true_type_b = dealias_type(b);

	//Unequal type classes is an automatic false
	if(true_type_a->type_class != true_type_b->type_class){
		return FALSE;
	}

	/**
	 * We may eventually elaborate more on this, but for right now, it is
	 * sufficient to just compare the raw pointers to see if they're
	 * equal or not
	 */
	if(true_type_a->type_class != TYPE_CLASS_FUNCTION_SIGNATURE){
		return true_type_a == true_type_b ? TRUE : FALSE;
	} else {
		return function_signatures_equivalent(a, b);
	}
}


/**
 * Are two types basically equivalent for function overloading? This is a middle
 * ground between types_identical, which is very strict, and types_assignable, which
 * is very lenient. Only basic types are going to be allowed to differ, but for example,
 * an i8 in an i32 slot is going to be considered equivalent
 */
u_int8_t types_overloading_equivalent(generic_type_t* destination, generic_type_t* source){
	//Let's first dealias both types
	generic_type_t* true_destination = dealias_type(destination);
	generic_type_t* true_source = dealias_type(source);

	//Unequal type classes is an automatic false
	if(true_destination->type_class != true_source->type_class){
		return FALSE;
	}

	/**
	 * Step 1: traditional types_identical logic that compares these
	 * two types. If this step gives us a TRUE then we're done
	 */
	u_int8_t equivalent = FALSE;
	if(true_destination->type_class != TYPE_CLASS_FUNCTION_SIGNATURE){
		equivalent =  true_destination == true_source ? TRUE : FALSE;
	} else {
		equivalent = function_signatures_equivalent(true_destination, true_source);
	}

	//We already have our true so get out
	if(equivalent == TRUE){
		return TRUE;
	}

	/**
	 * Step 2: for basic types we do something a bit special. If the
	 * basic types would be assignable without changing register class
	 * (SSE/gen purpose), then we'll consider them equivalent
	 */
	if(true_destination->type_class == TYPE_CLASS_BASIC){
		/**
		 * Case 1: non-float to non-float -> compare sizes
		 * Case 2: non-float to float -> false
		 * Case 3: float to non-float -> false
		 * Case 4: float to float -> compare sizes
		 */
		if(IS_FLOATING_POINT(true_destination) == FALSE){
			if(IS_FLOATING_POINT(true_source) == FALSE){
				equivalent = true_destination->type_size >= true_source->type_size ? TRUE : FALSE;
			} else {
				equivalent = FALSE;
			}

		} else {
			if(IS_FLOATING_POINT(true_source) == FALSE){
				equivalent = FALSE;
			} else {
				equivalent = true_destination->type_size >= true_source->type_size ? TRUE : FALSE;
			}
		}
	}

	return equivalent;
}


/**
 * Convert a given basic type to the unsigned version of itself. We will *not*
 * perform any size manipulation here
 *
 * We'll need this because we always coerce to unsigned, *not* to signed,
 * if one operand in a certain equation is unsigned
 */
static inline generic_type_t* convert_to_unsigned_version(type_symtab_t* symtab, generic_type_t* type){
	//Switch based on what we have
	switch(type->basic_type_token){
		//Char is already unsigned
		case CHAR:
			return lookup_type_name_only(symtab, "char", type->mutability)->type;
		case U8:
		case I8:
		case BOOL:
			return lookup_type_name_only(symtab, "u8", type->mutability)->type;
		case U16:
		case I16:
			return lookup_type_name_only(symtab, "u16", type->mutability)->type;
		case U32:
		case I32:
			return lookup_type_name_only(symtab, "u32", type->mutability)->type;
		case U64:
		case I64:
			return lookup_type_name_only(symtab, "u64", type->mutability)->type;
		//We should never get here
		default:
			printf("Fatal internal compiler error: Invalid unsigned coercion detected\n");
			exit(1);
	}
}


/**
 * Apply signedness coercion for basic types a and b
 *
 * Signedness coercion *always* comes first before widening conversions
 */
static inline void basic_type_signedness_coercion(type_symtab_t* symtab, generic_type_t** a, generic_type_t** b){
	//Floats are never not signed, so this is useless for them
	if((*a)->basic_type_token == F32 || (*a)->basic_type_token == F64){
		return;
	}

	//If a is unsigned, b must automatically go to unsigned
	if(is_type_signed(*a) == FALSE){
		//Convert b
		*b = convert_to_unsigned_version(symtab, *b);
		return;
	}

	//Likewise, if b is unsigned, then a must automatically go to unsigned
	if(is_type_signed(*b) == FALSE){
		//Convert a
		*a = convert_to_unsigned_version(symtab, *a);
		return;
	}
}


/**
 * Widen the given type to the target size. We will not change the variety of our type(i.e. no signed changes,
 * no float to int or vice versa), we will only widen the size
 */
static inline void widen_basic_type_to_given_size(type_symtab_t* symtab, generic_type_t** type, int32_t target_size){
	//Just to help us stay organized
	typedef enum {
		WIDEN_SIGNED,
		WIDEN_UNSIGNED,
		WIDEN_FLOAT,
	} widening_type_t;

	//Let's first determine what general classication of type this is
	widening_type_t classification;
	switch((*type)->basic_type_token){
		case F32:
		case F64:
			classification = WIDEN_FLOAT;
			break;

		case I8:
		case I16:
		case I32:
		case I64:
			classification = WIDEN_SIGNED;
			break;

		case CHAR:
		case BOOL:
		case U8:
		case U16:
		case U32:
		case U64:
			classification = WIDEN_UNSIGNED;
			break;

		default:
			fprintf(stderr, "Fatal internal compiler error. Invalid basic type given to type widener\n");
			exit(1);
	}

	/**
	 * Now based on the general class of type that we got, we will widen as we
	 * see fit here
	 */
	switch(classification){
		case WIDEN_FLOAT:
			switch(target_size){
				//Do nothing, all floats are at least 4 bytes large
				case 4:
					break;

				case 8:
					*type = lookup_type_name_only(symtab, "f64", (*type)->mutability)->type;
					break;

				default:
					fprintf(stderr, "Fatal internal compiler error. Invalid widen to size of %d given for float\n", target_size);
					exit(1);
			}

			break;

		case WIDEN_SIGNED:
			switch(target_size){
				//Do nothing - all ints are at least 1 byte large
				case 1:
					break;
				
				case 2:
					*type = lookup_type_name_only(symtab, "i16", (*type)->mutability)->type;
					break;

				case 4:
					*type = lookup_type_name_only(symtab, "i32", (*type)->mutability)->type;
					break;

				case 8:
					*type = lookup_type_name_only(symtab, "i64", (*type)->mutability)->type;
					break;

				default:
					fprintf(stderr, "Fatal internal compiler error. Invalid widen to size of %d given for signed integer\n", target_size);
					exit(1);
			}

			break;

		case WIDEN_UNSIGNED:
			switch(target_size){
				//Do nothing - all ints are at least 1 byte large
				case 1:
					break;
				
				case 2:
					*type = lookup_type_name_only(symtab, "u16", (*type)->mutability)->type;
					break;

				case 4:
					*type = lookup_type_name_only(symtab, "u32", (*type)->mutability)->type;
					break;

				case 8:
					*type = lookup_type_name_only(symtab, "u64", (*type)->mutability)->type;
					break;

				default:
					fprintf(stderr, "Fatal internal compiler error. Invalid widen to size of %d given for unsigned integer\n", target_size);
					exit(1);
			}

			break;
	}
}


/**
 * Apply standard widening coercion for basic types. All that this does is expand the 
 * existing type class based on the overall largest size. For example, if we have an i8 and a u32,
 * we would expand the i8 to an i32(no signedness change)
 */
static inline void basic_type_widening_type_coercion(type_symtab_t* symtab, generic_type_t** a, generic_type_t** b){
	//Extract these for convenience
	int32_t a_type_size = (*a)->type_size;
	int32_t b_type_size = (*b)->type_size;

	//What size are we widening too? This is always the largest of the two
	int32_t widen_to_size;
	if(a_type_size > b_type_size){
		widen_to_size = a_type_size;
	} else {
		widen_to_size = b_type_size;
	}

	//Let the helper perform the widening that is needed
	widen_basic_type_to_given_size(symtab, a, widen_to_size);
	widen_basic_type_to_given_size(symtab, b, widen_to_size);
}


/**
 * We'll always go from integers to floating points, if there is at least one float in the
 * operation
 *
 * Go from an integer to a floating point number
 */
static inline void integer_to_floating_point(type_symtab_t* symtab, generic_type_t** a){
	//Go based on what we have as our basic type
	switch((*a)->basic_type_token){
		//These all decome f32's
		case BOOL:
		case U8:
		case I8:
		case CHAR:
		case U16:
		case I16:
		case U32:
		case I32:
			*a = lookup_type_name_only(symtab, "f32", (*a)->mutability)->type;
			
			break;

		//These become f64's
		case U64:
		case I64:
			*a = lookup_type_name_only(symtab, "f64", (*a)->mutability)->type;

			break;

		//This should never happen
		default:
			printf("Fatal internal compiler error: attempt to coerce a non-integer to a floating point value\n");
			exit(1);
	}
}


/**
 * Handle coercions from integers up to floating point numbers. This will only occur when one
 * of the numbers is a floating point value. Note that it is entirely possible for neither
 * a or b to be floats, in which case we take no action
 */
static inline void handle_floating_point_coercion(type_symtab_t* symtab, generic_type_t** a, generic_type_t** b){
	u_int8_t a_is_float = ((*a)->basic_type_token == F32 || (*a)->basic_type_token == F64) ? TRUE : FALSE;
	u_int8_t b_is_float = ((*b)->basic_type_token == F32 || (*b)->basic_type_token == F64) ? TRUE : FALSE;

	//They are both floating point values, so we don't need to
	//do anything
	if(a_is_float == TRUE && b_is_float == TRUE){
		return;
	}

	//Likewise, they are both not floating point values,
	//so we also don't need to do anything
	if(a_is_float == TRUE && b_is_float == TRUE){
		return;
	}

	//Once we get here, we know that there is a mismatch. If a is the float,
	//then b is not, and vice versa

	//Handle where a is a float, b is not
	if(a_is_float == TRUE){
		//Convert b to it's equivalent float value
		integer_to_floating_point(symtab, b);
	}

	//Handle where b is a float, a is not
	if(b_is_float == TRUE){
		//Convert a to it's equivalent float value
		integer_to_floating_point(symtab, a);
	}
}


/**
 * Determine the compatability for two types inside of a ternary expression. This presents a unqiue case
 * because a ternary type is, in a way, both an assignment and an operation rolled together. There are also
 * unqiue mutability constraints with ternary compatibility that will be explored here
 */
generic_type_t* determine_ternary_compatibility(void* symtab, generic_type_t** a, generic_type_t** b){
	/**
	 * For structs/unions, we can copy them over to eachother but they'll have
	 * to be they have to be assignable to one another
	 */
	if((*a)->type_class == TYPE_CLASS_STRUCT || (*a)->type_class == TYPE_CLASS_UNION){
		/**
		 * If either way works(a to b or b to a), we will then go through and
		 * perform mutability coercion on the two types. Mutability coercion
		 * will ensure that we are maintaining the lowest level of mutability
		 */
		if(types_assignable(*a, *b) != NULL || types_assignable(*b, *a) != NULL){
			/**
			 * If a is mutable, then this all hinges on b being mutable or not. If 
			 * b is also mutable, then we will have a mutable type. But if b is not
			 * mutable, then we will have an immutable type. Either way it hinges
			 * on b, so we just return b in the end regardless
			 */
			if((*a)->mutability == MUTABLE){
				return *b;

			/**
			 * It's not mutable. Whatever b's mutability is, we preserve the lowest
			 * mutability level which in this case is a's, so we return that
			 */
			} else {
				return *a;
			}

		} else {
			return NULL;
		}
	}

	/**
	 * For reference type assignability, the mutability level is very important
	 * We need to be sure that we we are not setting something that is immutable
	 * to a reference that is mutable or that would violate the entire structure
	 * of the mutability. For this reason, if we're assigning pointers in a ternary,
	 * we always take the lowest mutability level
	 */
	if((*a)->type_class == TYPE_CLASS_POINTER){
		switch((*b)->type_class){
			case TYPE_CLASS_POINTER:
				if(pointer_types_compatible_ignore_mutability(*a, *b) == NULL){
					return NULL;
				}

				/**
				 * If a is not mutable, then we just return that. If a
				 * is mutable, then we return whatever b has in store
				 * for us
				 */
				if((*a)->mutability == MUTABLE){
					return *b;
				} else {
					return *a;
				}

			/**
			 * For basic types it needs to be an integer. We return 
			 * a's type
			 */
			case TYPE_CLASS_BASIC:
				switch((*b)->basic_type_token){
					case VOID:
					case F32:
					case F64:
						return NULL;
					default:
						return *a;
				}

			/**
			 * Something invalid here
			 */
			default:
				return NULL;
		}
	}
	
	/**
	 * For reference type assignability, the mutability level is very important
	 * We need to be sure that we we are not setting something that is immutable
	 * to a reference that is mutable or that would violate the entire structure
	 * of the mutability. For this reason, if we're assigning pointers in a ternary,
	 * we always take the lowest mutability level
	 */
	if((*b)->type_class == TYPE_CLASS_POINTER){
		switch((*a)->type_class){
			case TYPE_CLASS_POINTER:
				if(pointer_types_compatible_ignore_mutability(*b, *a) == NULL){
					return NULL;
				}

				/**
				 * If a is not mutable, then we just return that. If a
				 * is mutable, then we return whatever b has in store
				 * for us
				 */
				if((*b)->mutability == MUTABLE){
					return *a;
				} else {
					return *b;
				}

			/**
			 * For basic types it needs to be an integer. We return 
			 * a's type
			 */
			case TYPE_CLASS_BASIC:
				switch((*a)->basic_type_token){
					case VOID:
					case F32:
					case F64:
						return NULL;
					default:
						return *b;
				}

			/**
			 * Something invalid here
			 */
			default:
				return NULL;
		}
	}

	/**
	 * For function pointer types we can leverage the types_assignable rule
	 * to determine if they're compatable or not. We will not do anything
	 * with coercion because function types cannot be coerced
	 */
	if((*a)->type_class == TYPE_CLASS_FUNCTION_SIGNATURE){
		return types_assignable(*a, *b);
	}

	/**
	 * We'll need this to be a basic or size type to
	 * have this work
	 */
	if((*a)->type_class != TYPE_CLASS_BASIC || (*b)->type_class != TYPE_CLASS_BASIC){
		return NULL;
	}

	//Floating point coercion handling
	handle_floating_point_coercion(symtab, a, b);

	//Perform any signedness correction that is needed
	basic_type_signedness_coercion(symtab, a, b);

	//We already know that we only have basic types here. We can apply the standard widening conversion
	basic_type_widening_type_coercion(symtab, a, b);

	//We'll return a final comparison type of bool 
	return *a;
}


/**
 * Are two types compatible with one another for a given operator? Note that by the time 
 * we get here, we guarantee that the types themselves on their own are valid for this operator.
 * The question then becomes are they valid together
 *
 * If the types are not compatible, we'll return a NULL. If they are compatible, we will coerce the
 * types appropriately for size/signedness constraints and return the type that they were both
 * coerced into
 *
 * Floating point: If we are doing operations between floating points and integers, floating point will
 * always dominate. This means that the integer value will itself be converted into a floating point value 
 * for the duration of the operation
 */
generic_type_t* determine_compatability_and_coerce(void* symtab, generic_type_t** a, generic_type_t** b, ollie_token_t op){
	//For convenience
	symtab = (type_symtab_t*)symtab;

	//Before we go any further - make sure these types are fully raw(They should be anyways, but insurance never hurts)
	*a = dealias_type(*a);
	*b = dealias_type(*b);

	/**
	 * If a or b are enumerated types we will just go right
	 * to their underlying integer types
	 */
	if((*a)->type_class == TYPE_CLASS_ENUMERATED){
		*a = (*a)->internal_values.enum_integer_type;
	}

	if((*b)->type_class == TYPE_CLASS_ENUMERATED){
		*b = (*b)->internal_values.enum_integer_type;
	}
	
	/**
	 * We'll go through based on the operator and see what we can get out
	 */
	switch(op){
		/**
		 * Addition/subtraction is valid for floats, integers, pointers and arrays. For 
		 * addition/subtraction with pointers, special detail is required and
		 * we will actually not coerce in here specifically
		 */
		case PLUS:
		case MINUS:
			//If a is a pointer type
			if((*a)->type_class == TYPE_CLASS_POINTER){
				//If this is not a basic type, all other conversion is bad
				if((*b)->type_class != TYPE_CLASS_BASIC){
					return NULL;
				}

				//The only basic types that do not work here are floats and void
				switch((*b)->basic_type_token){
					case F32:
					case F64:
					case VOID:
						return NULL;
					default:
						break;
				}

				//If we get here, we know that B is valid for this. We will now expand it to be of type u64
				*b = lookup_type_name_only(symtab, "u64", (*a)->mutability)->type;

				//Give back the pointer type as the result
				return *a;

			//If a is an array, then we need to do a similar check
			} else if((*a)->type_class == TYPE_CLASS_ARRAY){
				//If this is not a basic type, all other conversion is bad
				if((*b)->type_class != TYPE_CLASS_BASIC){
					return NULL;
				}

				//The only basic types that do not work here are floats and void
				switch((*b)->basic_type_token){
					case F32:
					case F64:
					case VOID:
						return NULL;
					default:
						break;
				}

				//If we get here, we know that B is valid for this. We will now expand it to be of type u64
				*b = lookup_type_name_only(symtab, "u64", (*a)->mutability)->type;

				//Give back the pointer type as the result
				return *a;
			}
			
			//If b is a pointer type. This is teh exact same scenario as a
			if((*b)->type_class == TYPE_CLASS_POINTER){
				//If this is not a basic type, all other conversion is bad
				if((*a)->type_class != TYPE_CLASS_BASIC){
					return NULL;
				}

				//The only basic types that do not work here are floats and void
				switch((*a)->basic_type_token){
					case F32:
					case F64:
					case VOID:
						return NULL;
					default:
						break;
				}

				//If we get here, we know that B is valid for this. We will now expand it to be of type u64
				*a = lookup_type_name_only(symtab, "u64", (*b)->mutability)->type;

				//Give back the pointer type as the result
				return *b;

			//Very similar rules if b is also an array
			} else if((*b)->type_class == TYPE_CLASS_ARRAY){
				//If this is not a basic type, all other conversion is bad
				if((*a)->type_class != TYPE_CLASS_BASIC){
					return NULL;
				}

				//The only basic types that do not work here are floats and void
				switch((*a)->basic_type_token){
					case F32:
					case F64:
					case VOID:
						return NULL;
					default:
						break;
				}

				//If we get here, we know that B is valid for this. We will now expand it to be of type u64
				*a = lookup_type_name_only(symtab, "u64", (*b)->mutability)->type;

				//Give back the pointer type as the result
				return *b;
			}

			//At this point if these are not basic types, we're done
			if((*a)->type_class != TYPE_CLASS_BASIC || (*b)->type_class != TYPE_CLASS_BASIC){
				return NULL;
			}

			//Floating point values are totally fine here,
			//we just need to handle the coercion of them appropriately
			//This helper rule will deal with any coercions from floats
			//to ints
			handle_floating_point_coercion(symtab, a, b);

			//Perform any signedness correction that is needed
			basic_type_signedness_coercion(symtab, a, b);

			//We already know that these are basic types only here. We can
			//apply the standard widening type coercion
			basic_type_widening_type_coercion(symtab, a, b);

			//Give back a
			return *a;

		//These two rules are valid for integers and pointers
		case DOUBLE_AND:
		case DOUBLE_OR:
			//If a is a pointer type
			if((*a)->type_class == TYPE_CLASS_POINTER){
				//If b is a another pointer, then that's fine
				if((*b)->type_class == TYPE_CLASS_POINTER){
					//We'll return a final comparison type of u64
					return lookup_type_name_only(symtab, "u64", (*a)->mutability)->type;
				}

				//If this is not a basic type, all other conversion is bad
				if((*b)->type_class != TYPE_CLASS_BASIC){
					return NULL;
				}

				//Pointers are not compatible with floats in a comparison sense
				switch((*b)->basic_type_token){
					case F32:
					case F64:
					case VOID:
						return NULL;
					default:
						break;
				}

				//If we get here, we know that B is valid for this. We will now expand it to be of type u64
				*b = lookup_type_name_only(symtab, "u64", (*a)->mutability)->type;

				//Give back the u64 type as the result
				return lookup_type_name_only(symtab, "bool", (*a)->mutability)->type;
			}
			
			//If b is a pointer type. This is teh exact same scenario as a
			if((*b)->type_class == TYPE_CLASS_POINTER){
				//If b is a another pointer, then that's fine
				if((*a)->type_class == TYPE_CLASS_POINTER){
					//We'll return a final comparison type of u64
					return lookup_type_name_only(symtab, "u64", (*a)->mutability)->type;
				}

				//If this is not a basic type, all other conversion is bad
				if((*a)->type_class != TYPE_CLASS_BASIC){
					return NULL;
				}

				//Pointers are not compatible with floats in a comparison sense
				switch((*a)->basic_type_token){
					case F32:
					case F64:
					case VOID:
						return NULL;
					default:
						break;
				}

				//If we get here, we know that B is valid for this. We will now expand it to be of type u64
				*a = lookup_type_name_only(symtab, "u64", (*b)->mutability)->type;

				//Give back the u64 type as the result
				return lookup_type_name_only(symtab, "bool", (*b)->mutability)->type;
			}

			//At this point if these are not basic types, we're done
			if((*a)->type_class != TYPE_CLASS_BASIC || (*b)->type_class != TYPE_CLASS_BASIC){
				return NULL;
			}

			/**
			 * We will not perform any signedness conversion on the two of these, since in the
			 * end we will be using flags anyways. We will only perform the widening conversion
			 * and a floating point coercion if needed
			 */

			//Do the floating point coercion
			handle_floating_point_coercion(symtab, a, b);

			//We already know that these are basic types only here. We can
			//apply the standard widening type coercion
			basic_type_widening_type_coercion(symtab, a, b);

			//Give back a
			return lookup_type_name_only(symtab, "bool", (*a)->mutability)->type;

		/**
		 * Modulus types only have integers to worry about. As always, we will
		 * apply the standard widening/signed type coersion here
		 *
		 * NOTE: We know for a fact that modulus only works on basic types that are integers *and*
		 * enumerations
		 */
		case L_SHIFT:
		case R_SHIFT:
		case SINGLE_AND:
		case SINGLE_OR:
		case MOD:
		case CARROT:
			//We always apply the signedness coercion first
			basic_type_signedness_coercion(symtab, a, b);

			//We already know that these are basic types only here. We can
			//apply the standard widening type coercion
			basic_type_widening_type_coercion(symtab, a, b);
		
			//Give this back once down
			return *a;

		/**
		 * Division and multiplication are valid for integers and floating point numbers
		 *
		 * We will first aply the floating point conversion here if we need to. Following that, 
		 * we will apply any needed signedness coercion and any needed widening coercion
		 */
		case F_SLASH:
		case STAR:
			//Floating point coercion
			handle_floating_point_coercion(symtab, a, b);

			//Perform any signedness correction that is needed
			basic_type_signedness_coercion(symtab, a, b);

			//We already know that we only have basic types here. We can apply
			//the standard widening conversion
			basic_type_widening_type_coercion(symtab, a, b);

			//We'll give back *a once we're finished
			return *a;

		/**
		 * Relational operators will apply normal conversion rules. If we have
		 * a pointer, we will coerce the other integer to a u64
		 */
		case G_THAN:
		case G_THAN_OR_EQ:
		case L_THAN:
		case L_THAN_OR_EQ:
		case DOUBLE_EQUALS:
		case NOT_EQUALS:
			//If a is a pointer type
			if((*a)->type_class == TYPE_CLASS_POINTER){
				//If b is a another pointer, then that's fine
				if((*b)->type_class == TYPE_CLASS_POINTER){
					//We'll return a final comparison type of u64
					return lookup_type_name_only(symtab, "bool", (*a)->mutability)->type;
				}

				//If this is not a basic type, all other conversion is bad
				if((*b)->type_class != TYPE_CLASS_BASIC){
					return NULL;
				}

				//Pointers are not compatible with floats in a comparison sense
				if((*b)->basic_type_token == F32 || (*b)->basic_type_token == F64){
					return NULL;
				}

				//If we get here, we know that B is valid for this. We will now expand it to be of type u64
				*b = lookup_type_name_only(symtab, "u64", (*a)->mutability)->type;

				//This will always return a boolean
				return lookup_type_name_only(symtab, "bool", (*a)->mutability)->type;
			}
			
			//If b is a pointer type. This is teh exact same scenario as a
			if((*b)->type_class == TYPE_CLASS_POINTER){
				//If b is a another pointer, then that's fine
				if((*a)->type_class == TYPE_CLASS_POINTER){
					//We'll return a final comparison type of bool 
					return lookup_type_name_only(symtab, "bool", (*a)->mutability)->type;
				}

				//If this is not a basic type, all other conversion is bad
				if((*a)->type_class != TYPE_CLASS_BASIC){
					return NULL;
				}

				//Pointers are not compatible with floats in a comparison sense
				if((*a)->basic_type_token == F32 || (*a)->basic_type_token == F64){
					return NULL;
				}

				//If we get here, we know that B is valid for this. We will now expand it to be of type u64
				*a = lookup_type_name_only(symtab, "u64", (*b)->mutability)->type;

				//We'll return a final comparison type of bool 
				return lookup_type_name_only(symtab, "bool", (*b)->mutability)->type;
			}

			//At this point if these are not basic types, we're done
			if((*a)->type_class != TYPE_CLASS_BASIC || (*b)->type_class != TYPE_CLASS_BASIC){
				return NULL;
			}

			//Handle the floating point coercion
			handle_floating_point_coercion(symtab, a, b);

			//Perform any signedness correction that is needed
			basic_type_signedness_coercion(symtab, a, b);

			//We already know that we only have basic types here. We can apply
			//the standard widening conversion
			basic_type_widening_type_coercion(symtab, a, b);

			//We need to use either a bool or an i8 if they're signed. Internally,
			//these are treated the same
			generic_type_t* return_type;

			//Is it signed? If so use the i8
			if(is_type_signed(*a) == TRUE){
				return_type = lookup_type_name_only(symtab, "i8", (*a)->mutability)->type;
			} else {
				return_type = lookup_type_name_only(symtab, "bool", (*a)->mutability)->type;
			}

			//We'll return a final comparison type of bool 
			return return_type;

		default:
			return NULL;
	}
}


/**
 * Is the given unary operation valid for the type that was specificed?
 */
u_int8_t is_unary_operation_valid_for_type(generic_type_t* type, ollie_token_t unary_op){
	//Just to be safe, we'll dealias is
	type = dealias_type(type);

	/**
	 * Some types are just always invalid for a unary
	 * expression. We'll gate those out now
	 */
	switch (type->type_class) {
		case TYPE_CLASS_FUNCTION_SIGNATURE:
		case TYPE_CLASS_ELABORATIVE:
		case TYPE_CLASS_ERROR:
			return FALSE;
		default:
			break;
	}

	/**
	 * Now we'll go based on the unary operator and check
	 * validity for each of the several kinds that we have
	 */
	switch (unary_op) {
		/**
		 * Pre-increment is only valid for basic types
		 * and pointers. It is not valid for booleans
		 * or void types
		 */
		case PLUSPLUS:
		case MINUSMINUS:
			switch(type->type_class){
				case TYPE_CLASS_BASIC:
					if(type->basic_type_token == VOID || type->basic_type_token == BOOL){
						return FALSE;
					}

					return TRUE;

				case TYPE_CLASS_POINTER:
					return TRUE;

				default:
					return FALSE;
			}

		/**
		 * We can only dereference arrays and pointers
		 */
		case STAR:
			switch(type->type_class){
				case TYPE_CLASS_ARRAY:
				case TYPE_CLASS_POINTER:
					return TRUE;
				default:
					return FALSE;
			}

		/**
		 * Most types can have their address taken. The exceptions would be
		 * error types
		 */
		case SINGLE_AND:
			if(type->type_class == TYPE_CLASS_ERROR){
				return FALSE;
			}

			//Can't take the address of void
			if(type->type_class == TYPE_CLASS_BASIC && type->basic_type_token == VOID){
				return FALSE;
			}

			return TRUE;

		/**
		 * We can negate basic types and enumerations
		 */
		case MINUS:
			switch(type->type_class){
				case TYPE_CLASS_ENUMERATED:
					return TRUE;

				case TYPE_CLASS_BASIC:
					if(type->basic_type_token == VOID || type->basic_type_token == BOOL){
						return FALSE;
					}

					return TRUE;

				default:
					return FALSE;
			}

		/**
		 * We can take the logical not of basically anything. Arrays, structs
		 * and unions are all addresses which are just 64 bit integers so they're valid
		 */
		case EXCLAMATION:
			switch(type->type_class){
				case TYPE_CLASS_ARRAY:
				case TYPE_CLASS_STRUCT:
				case TYPE_CLASS_POINTER:
				case TYPE_CLASS_UNION:
				case TYPE_CLASS_ENUMERATED:
					return TRUE;

				case TYPE_CLASS_BASIC:
					if(type->basic_type_token == VOID){
						return FALSE;
					}

					return TRUE;

				default:
					return FALSE;
			}

		/**
		 * Bitwise not is only valid for straight integers
		 */
		case B_NOT:
			switch(type->type_class){
				case TYPE_CLASS_ENUMERATED:
					return TRUE;

				case TYPE_CLASS_BASIC:
					switch(type->basic_type_token){
						case F32:
						case F64:
						case F128:
						case BOOL:
						case VOID:
							return FALSE;
						default:
							return TRUE;
					}

				default:
					return FALSE;
			}

		//Hard error if we ever get to the invalid unary token case
		default:
			fprintf(stderr, "Fatal internal compiler error: Unrecognized unary expression token of %s", operator_token_to_string(unary_op));
			return FALSE;
	}
}


/**
 * Is the given operation valid for the type that was specificed?
 */
u_int8_t is_binary_operation_valid_for_type(generic_type_t* type, ollie_token_t binary_op, side_type_t side){
	//Just to be safe, we'll always make sure here
	type = dealias_type(type);

	//Deconstructed basic type(since we'll be using it so much)
	ollie_token_t basic_type;

	/**
	 * Let's first check if we have any in a series of types that
	 * never make sense for any unary operation
	 */
	switch (type->type_class) {
		case TYPE_CLASS_UNION:
		case TYPE_CLASS_STRUCT:
		case TYPE_CLASS_FUNCTION_SIGNATURE:
		case TYPE_CLASS_ELABORATIVE:
		case TYPE_CLASS_ERROR:
			return FALSE;
		default:
			break;
	}

	/**
	 * It is never valid to do any kind of arithmetic with a void pointer, so if we have
	 * this we're done
	 */
	if(type->internal_values.is_void_pointer == TRUE){
		return FALSE;
	}

	//Switch based on what the operator is
	switch(binary_op){
		/**
		 * Shifting and modulus operators are valid only for integers
		 */
		case L_SHIFT:
		case R_SHIFT:
		case SINGLE_AND: //Bitwise and(&)
		case SINGLE_OR: //Bitwise or(|)
		case CARROT: //Exclusive or(^)
		case MOD:
			//Enumerated types are fine here, the one non-basic type that works
			if(type->type_class == TYPE_CLASS_ENUMERATED){
				return TRUE;
			}

			//If it's not a basic type we're done
			if(type->type_class != TYPE_CLASS_BASIC){
				return FALSE;
			}

			//Any kind of basic type except for floats/bool/void works
			switch(type->basic_type_token){
				case VOID:
				case BOOL:
				case F32:
				case F64:
					return FALSE;
				default:
					return TRUE;
			}

			break;

		/**
		 * The multiplication and division operators are valid for enums and all basic types with the exception of void
		 * and booleans
		 */
		case STAR:
		case F_SLASH:
			//Enumerated types are fine here, the one non-basic type that works
			if(type->type_class == TYPE_CLASS_ENUMERATED){
				return TRUE;
			}

			//If it's not a basic type we're done
			if(type->type_class != TYPE_CLASS_BASIC){
				return FALSE;
			}

			//Deconstruct this
			basic_type = type->basic_type_token;

			//Let's now just make sure that it is not a void or bool type
			if(basic_type == VOID || basic_type == BOOL){
				return FALSE;
			}

			//Otherwise if we make it all the way down here, this is fine
			return TRUE;


		/**
		 * Double or and double and are valid for pointers, enums, and
		 * all basic types with the exception of void
		 */
		case DOUBLE_OR:
		case DOUBLE_AND:
			switch(type->type_class){
				case TYPE_CLASS_ENUMERATED:
					return TRUE;
				case TYPE_CLASS_POINTER:
					return TRUE;
				case TYPE_CLASS_BASIC:
					if(type->basic_type_token == VOID){
						return FALSE;
					}
					
					return TRUE;

				default:
					return FALSE;
			}

			break;

		/**
		 * Non-equality comparison types are valid for all basic
		 * types besides VOID and booleans, as well as enums and pointers
		 */
		case L_THAN:
		case L_THAN_OR_EQ:
		case G_THAN:
		case G_THAN_OR_EQ:
			switch(type->type_class){
				/**
				 * All basic types except for void and bool
				 */
				case TYPE_CLASS_BASIC:
					if(type->basic_type_token == VOID || type->basic_type_token == BOOL){
						return FALSE;
					}

					return TRUE;

				//Enum types work
				case TYPE_CLASS_ENUMERATED:
					return TRUE;
					
				//Pointers work
				case TYPE_CLASS_POINTER:
					return TRUE;

				//Anything else doesn't
				default:
					return FALSE;
			}

			break;

		/**
		 * Equality comparison types are valid for all basic
		 * types besides void, as well as enums and pointers
		 */
		case NOT_EQUALS:
		case DOUBLE_EQUALS:
			switch(type->type_class){
				/**
				 * All basic types except for void
				 */
				case TYPE_CLASS_BASIC:
					if(type->basic_type_token == VOID){
						return FALSE;
					}

					return TRUE;

				//Enum types work
				case TYPE_CLASS_ENUMERATED:
					return TRUE;
					
				//Pointers work
				case TYPE_CLASS_POINTER:
					return TRUE;

				//Anything else doesn't
				default:
					return FALSE;
			}

			break;

		/**
		 * Subtraction is valid for floats, integers and enumerated types
		 *
		 * It is valid for pointers *only* if the pointer is on the left side
		 * i.e. int* - int is good
		 * 		int - int* is not good
		 */
		case MINUS:
		case PLUS:
			switch(type->type_class){
				case TYPE_CLASS_BASIC:
					if(type->basic_type_token == VOID || type->basic_type_token == BOOL){
						return FALSE;
					}

					return TRUE;
					
				//Enum types work
				case TYPE_CLASS_ENUMERATED:
					return TRUE;

				//Pointers work so long as we're on the
				//left hand side
				case TYPE_CLASS_POINTER:
				case TYPE_CLASS_ARRAY:
					if(side != SIDE_TYPE_LEFT){
						return FALSE;
					}
				
					return TRUE;

				default:
					return FALSE;
			}

		default:
			fprintf(stderr, "Fatal internal compiler error: invalid binary operator %s found", operator_token_to_string(binary_op));
			exit(1);
	}
}


/**
 * Create a basic type dynamically
*/
generic_type_t* create_basic_type(char* type_name, ollie_token_t basic_type, mutability_type_t mutability){
	//Dynamically allocate
	generic_type_t* type = calloc(1, sizeof(generic_type_t));
	//Store the type class
	type->type_class = TYPE_CLASS_BASIC;
	//Defined line num is at -1 because it's a basic type
	type->line_number = -1;

	//Store the basic type token in here
	type->basic_type_token = basic_type;
	
	//Create and allocate the name
	dynamic_string_t name = dynamic_string_alloc();

	//Set this to be the type name
	dynamic_string_set(&name, type_name);

	//Set the type's mutability here
	type->mutability = mutability;

	//Set the name 
	type->type_name = name;

	//Assign the type in
	type->basic_type_token = basic_type;

	//Now we can immediately determine the size based on what the actual type is
	switch(basic_type){
		case CHAR:
		case I8:
		case U8:
		case BOOL:
			//1 BYTE
			type->type_size = 1;
			break;

		case I16:
		case U16:
			//2 BYTES
			type->type_size = 2;
			break;

		case I32:
		case U32:
		case F32:
			//4 BYTES
			type->type_size = 4;
			break;

		case VOID:
			//Special case -- 0 bytes
			type->type_size = 0;
			break;
			
		/**
		 * Double quad word type for memory copying. This is a 16
		 * byte type that requires the use of the XMM registers
		 */
		case F128:
			type->type_size = 16;
			break;
		default:
			//Otheriwse is 8 BYTES
			type->type_size = 8;
			break;
	}

	//This is always compelete at definition
	type->type_complete = TRUE;

	//This is contiguous
	type->memory_layout_type = MEMORY_LAYOUT_TYPE_CONTIGUOUS;

	//Give back the pointer, it will need to be freed eventually
	return type;
}


/**
 * Create the size type with a given mutability. We'd only ever expect
 * to call this on startup
 */
generic_type_t* create_size_type(generic_type_t* underlying_u32, mutability_type_t mutability){
	generic_type_t* type = calloc(1, sizeof(generic_type_t));

	//All size types are aliased
	type->type_class = TYPE_CLASS_ALIAS;

	//Give our name and mutability
	type->type_name = dynamic_string_alloc();
	dynamic_string_set(&(type->type_name), "size");
	type->mutability = mutability;

	//Save that we alias the underlying u32
	type->internal_types.aliased_type = underlying_u32;

	//The size type is always complete on definition and it is contiguous
	type->type_complete = TRUE;
	type->memory_layout_type = MEMORY_LAYOUT_TYPE_CONTIGUOUS;

	return type;
}


/**
 * Dynamically allocate and create an error type
 *
 * Error types are always immutable, so we do not need a mutability passed along here
 */
generic_type_t* create_error_type(char* type_name, u_int32_t line_number){
	//Allocate it first
	generic_type_t* type = calloc(1, sizeof(generic_type_t));

	//Make room for the name
	type->type_name = dynamic_string_alloc();
	dynamic_string_set(&(type->type_name), type_name);

	//Update the type, line number and mutability
	type->line_number = line_number;
	type->type_class = TYPE_CLASS_ERROR;
	type->mutability = NOT_MUTABLE;

	//Give it back
	return type;
}


/**
 * Dynamically allocate and create an elaborative stack param type
 */
generic_type_t* create_elaborative_type(generic_type_t* elaborates, u_int32_t line_number){
	//Allocate it first
	generic_type_t* type = calloc(1, sizeof(generic_type_t));

	//Make room for the name
	type->type_name = dynamic_string_alloc();

	//The name will always be "params <type>"
	dynamic_string_set(&(type->type_name), "params ");
	dynamic_string_concatenate(&(type->type_name), elaborates->type_name.string);

	//Update the type, line number and mutability
	type->line_number = line_number;
	type->type_class = TYPE_CLASS_ELABORATIVE;

	//Store the type that we are elaborating
	type->internal_types.elaborates = elaborates;

	//Elaborative param types themselves are always immutable
	type->mutability = NOT_MUTABLE;

	/**
	 * What does this type look like in memory? If an array type contains
	 * all non-pointer types, it's considered "contiguous". This means that
	 * the memory is laid out flat, all next to eachother. If an array holds 
	 * pointers, then this is a non-contiguous memory region
	 *
	 * Since arrays are always passed by pointer, they are also lumped in with
	 * pointers in being non-contiguous. This is especially important
	 * for elaborative types
	 */
	switch(elaborates->type_class){
		case TYPE_CLASS_POINTER:
			type->memory_layout_type = MEMORY_LAYOUT_TYPE_NON_CONTIGUOUS;
			break;

		/**
		 * Elaborative parameters of arrays do not pass arrays by copy - they instead
		 * pass pointers to arrays. This makes the data-structure non-contiguous. To avoid
		 * repeated conversions between the array type and the pointer type, we maintain
		 * the converted pointer type in a special field for easy access
		 */
		case TYPE_CLASS_ARRAY:
			type->internal_values.elaborated_array_pointer_equivalent = convert_array_type_to_equivalent_pointer(elaborates);
			type->memory_layout_type = MEMORY_LAYOUT_TYPE_NON_CONTIGUOUS;
			break;

		default:
			type->memory_layout_type = MEMORY_LAYOUT_TYPE_CONTIGUOUS;
			break;
	}

	//Give it back
	return type;
}


/**
 * Create a pointer type dynamically. In order to have a pointer type, we must also
 * have what it points to.
 */
generic_type_t* create_pointer_type(generic_type_t* points_to, u_int32_t line_number, mutability_type_t mutability){
	generic_type_t* type = calloc(1,  sizeof(generic_type_t));

	//Pointer type class
	type->type_class = TYPE_CLASS_POINTER;

	//Where was it declared
	type->line_number = line_number;

	//Is this mutable or not?
	type->mutability = mutability;

	//Clone the string
	type->type_name = clone_dynamic_string(&(points_to->type_name));

	//Add the star at the end
	dynamic_string_add_char_to_back(&(type->type_name), '*');

	//We need to determine if this is a generic(void) pointer
	if(points_to->type_class == TYPE_CLASS_BASIC && points_to->basic_type_token == VOID){
		type->internal_values.is_void_pointer = TRUE;

	//If we're pointing to a void*, we'll also need to carry that up the chain
	} else if(points_to->type_class == TYPE_CLASS_POINTER && points_to->internal_values.is_void_pointer == TRUE){
		type->internal_values.is_void_pointer = TRUE;
	}

	//Store what it points to
	type->internal_types.points_to = points_to;

	//This is always compelete at definition
	type->type_complete = TRUE;

	//A pointer is always 8 bytes(Ollie lang is for x86-64 only)
	type->type_size = 8;

	/**
	 * What does this type look like in memory? If a pointer type points
	 * to a non-pointer type, it's considered "contiguous". This means that
	 * the memory is laid out flat, all next to eachother. If a pointer
	 * points to another pointer, then this is a non-contiguous memory
	 * region
	 */
	if(points_to->type_class != TYPE_CLASS_POINTER){
		type->memory_layout_type = MEMORY_LAYOUT_TYPE_CONTIGUOUS;
	} else {
		type->memory_layout_type = MEMORY_LAYOUT_TYPE_NON_CONTIGUOUS;
	}

	return type;
}


/**
 * Determine where we need to insert the bounds inside of the array type names itself
 * 
 * Some examples:
 *  Array of 5 i32's -> i32[5]
 *  Array of 3 i32[4] -> i32[3][4](most common case for us)
 * 	Array of 5 i32* -> i32*[5]
 * 	Array of 7 i32*[5] -> i32*[7][5]
 * 	Array of 55 array pointers i32[5]* -> i32[5]*[55]
 */
static inline void insert_bounds_into_type_name(generic_type_t* type, char* bounds_buffer){
	//For use in our hunt
	int32_t insertion_index;
	u_int8_t in_brackets;

	//Go based on what the member type is
	switch(type->internal_types.member_type->type_class){
		/**
		 * These types are all easy - we just need to insert our bounds
		 * buffer at the very back of the string
		 */
		case TYPE_CLASS_BASIC:
		case TYPE_CLASS_STRUCT:
		case TYPE_CLASS_ENUMERATED:
		case TYPE_CLASS_UNION:
		case TYPE_CLASS_POINTER:
			dynamic_string_insert_string_at_index(&(type->type_name), bounds_buffer, type->type_name.current_length);
			break;

		/**
		 * For an array type, we are now creating an array of arrays. So, we need to run through
		 * here and figure out where the very last chunk of array indices are and insert our bounds
		 * right before there
		 *
		 * Example(this is a very forced one to illustrate a point)
		 * 	 Array of 6 i32[5]*[4]
		 * 	 				   ^
		 * 	 				   |
		 * 	 Final Result: i32[5]*[6][4]
		 */
		case TYPE_CLASS_ARRAY:
			//By default we aren't in brackets
			in_brackets = FALSE;

			/**
			 * Strategy: Run through the string backwards until we find 
			 * a "*", or until we find a character that is not inside of 
			 * brackets itself
			 */
			for(insertion_index = type->type_name.current_length - 1; insertion_index >= 0; insertion_index--){
				switch(type->type_name.string[insertion_index]){
					case ']':
						in_brackets = TRUE;
						break;

					case '[':
						in_brackets = FALSE;
						break;

					/**
					 * If we're in brackets then this is something totally ordinary, but if
					 * we're not, we've found what we need
					 */
					case '1':
					case '2':
					case '3':
					case '4':
					case '5':
					case '6':
					case '7':
					case '8':
					case '9':
						//Escape
						if(in_brackets == FALSE){
							//Bump this up so we don't corrupt the actual type
							insertion_index++;
							goto insertion_step;
						}

						break;

					default:
						//Bump this up so we don't corrupt the actual type
						insertion_index++;
						goto insertion_step;
				}

			}

	insertion_step:
			dynamic_string_insert_string_at_index(&(type->type_name), bounds_buffer, insertion_index);
			break;

		//Our default strategy is just to put it in the back
		default:
			dynamic_string_insert_string_at_index(&(type->type_name), bounds_buffer, type->type_name.current_length);
			break;
	}
}


/**
 * Create an array type dynamically. In order to have an array type, we must also know
 * what type its memebers are and the size of the array
 *
 * In ollie language, static arrays must have their overall size known at compile time.
 */
generic_type_t* create_array_type(generic_type_t* points_to, u_int32_t line_number, u_int32_t num_members, mutability_type_t mutability){
	//Declare a temporary bounds buffer here
	char bounds_buffer[1000];

	//Allocate it
	generic_type_t* type = calloc(1,  sizeof(generic_type_t));

	//Array type class
	type->type_class = TYPE_CLASS_ARRAY;

	//Is this a mutable type or not?
	type->mutability = mutability;

	//Where was it declared
	type->line_number = line_number;

	//Clone the string
	type->type_name = clone_dynamic_string(&(points_to->type_name));


	//Store what it points to
	type->internal_types.member_type = points_to;

	//Store the number of members
	type->internal_values.num_members = num_members;

	//Store this in here
	type->type_size = points_to->type_size * num_members;

	//This type is considered complete *unless* it's size is 0
	if(type->type_size != 0){
		type->type_complete = TRUE;
	}

	//Only if we have more than 0 members
	if(num_members != 0){
		//Write out our members string
		snprintf(bounds_buffer, 1000, "[%d]", num_members);
	} else {
		snprintf(bounds_buffer, 1000, "[]");
	}
	
	/**
	 * We know need to crawl through the type name and find
	 * the index either at the end of the pointer types(*) 
	 * or right before the array specifier. Once we've done
	 * this we'll be able to properly insert our type name
	 */
	insert_bounds_into_type_name(type, bounds_buffer);

	/**
	 * What does this type look like in memory? If an array type contains
	 * all non-pointer types, it's considered "contiguous". This means that
	 * the memory is laid out flat, all next to eachother. If an array holds 
	 * pointers, then this is a non-contiguous memory region
	 */
	if(points_to->type_class != TYPE_CLASS_POINTER){
		type->memory_layout_type = MEMORY_LAYOUT_TYPE_CONTIGUOUS;
	} else {
		type->memory_layout_type = MEMORY_LAYOUT_TYPE_NON_CONTIGUOUS;
	}

	return type;
}


/**
 * If we are inserting bounds into an array type, then we know that the
 * array type previously had no bounds at all. This is really only came
 * upon in the case of initializers. Since we only do this for one array
 * type at a time, we'll essentialy need to reconstruct the array as we 
 * go here
 */
void insert_bounds_for_array(generic_type_t* array_type){
	//Buffer for the member count
	char bounds_buffer[100];

	//Get the member count and member type out
	int32_t member_count = array_type->internal_values.num_members;
	generic_type_t* member_type = array_type->internal_types.member_type;

	sprintf(bounds_buffer, "%d", member_count);

	/**
	 * Clear out the old array type
	 */
	clear_dynamic_string(&(array_type->type_name));

	//First put the old type name back in
	dynamic_string_set(&(array_type->type_name), member_type->type_name.string);
	
	//Now generate and insert the array bounds
	sprintf(bounds_buffer, "[%d]", member_count);
	insert_bounds_into_type_name(array_type, bounds_buffer);
}


/**
 * Take in an array type and convert it to an equivalent pointer. The mutability will
 * remain unchanged. This is meant to represent the array's decay into a pointer
 */
generic_type_t* convert_array_type_to_equivalent_pointer(generic_type_t* array_type){
	//Extract the array's member type
	generic_type_t* member_type = array_type->internal_types.member_type;

	//Convert this into an array type
	generic_type_t* resultant_array_type = create_pointer_type(member_type, array_type->line_number, array_type->mutability);

	//And give it back - we will not be storing in the symtab
	return resultant_array_type;
}


/**
 * Dynamically allocate and create an enumerated type
 */
generic_type_t* create_enumerated_type(dynamic_string_t type_name, u_int32_t line_number, mutability_type_t mutability){
	//Dynamically allocate, 0 out
	generic_type_t* type = calloc(1, sizeof(generic_type_t));

	//Assign the class
	type->type_class = TYPE_CLASS_ENUMERATED;

	//Is this a mutable type or not?
	type->mutability = mutability;
	
	//Where is the declaration?
	type->line_number = line_number;

	//Store the name
	type->type_name = type_name;

	//Initialize the min/max values here to be good for sorting
	type->max_enum_value = INT32_MIN;
	type->min_enum_value = INT32_MAX;

	//Reserve space for the enum table
	type->internal_types.enumeration_table = dynamic_array_alloc();

	//This is always compelete at definition
	type->type_complete = TRUE;

	//This is contiguous as well
	type->memory_layout_type = MEMORY_LAYOUT_TYPE_CONTIGUOUS;

	return type;
}


/**
 * Dynamically allocate and create an anonymous struct type
 */
generic_type_t* create_anonymous_struct_type(u_int32_t line_number, mutability_type_t mutability){
	generic_type_t* type = calloc(1, sizeof(generic_type_t));

	//Assign the class
	type->type_class = TYPE_CLASS_STRUCT;
	
	//Assign the mutability
	type->mutability = mutability;

	//Where is the declaration?
	type->line_number = line_number;

	//Reserve dynamic array space for the struct table
	type->internal_types.struct_table = dynamic_array_alloc();

	//This is contiguous as well
	type->memory_layout_type = MEMORY_LAYOUT_TYPE_CONTIGUOUS;

	//This struct is anonymous
	type->is_anonymous = TRUE;

	//Give back the pointer
	return type;
}


/**
 * Dynamically allocate and create a constructed type
 */
generic_type_t* create_struct_type(dynamic_string_t type_name, u_int32_t line_number, mutability_type_t mutability){
	generic_type_t* type = calloc(1, sizeof(generic_type_t));

	//Assign the class
	type->type_class = TYPE_CLASS_STRUCT;
	
	//Assign the mutability
	type->mutability = mutability;

	//Where is the declaration?
	type->line_number = line_number;

	type->type_name = type_name;

	//Reserve dynamic array space for the struct table
	type->internal_types.struct_table = dynamic_array_alloc();

	//This is contiguous as well
	type->memory_layout_type = MEMORY_LAYOUT_TYPE_CONTIGUOUS;

	//Give back the pointer
	return type;
}


/**
 * Dynamically allocate and create a union type
 */
generic_type_t* create_union_type(dynamic_string_t type_name, u_int32_t line_number, mutability_type_t mutability){
	//Dynamically allocate the union type
	generic_type_t* type = calloc(1, sizeof(generic_type_t));

	//Store that this is a union
	type->type_class = TYPE_CLASS_UNION;

	//Move the name over
	type->type_name = type_name;

	//Save the mutability
	type->mutability = mutability;

	//The line number where this was created
	type->line_number = line_number;

	//Reserve the dynamic array as well
	type->internal_types.union_table = dynamic_array_alloc();

	//This is contiguous as well
	type->memory_layout_type = MEMORY_LAYOUT_TYPE_CONTIGUOUS;

	//And give the type pointer back
	return type;
}


/**
 * Dynamically allocate and create an anonymous union type
 */
generic_type_t* create_anonymous_union_type(u_int32_t line_number, mutability_type_t mutability){
	//Dynamically allocate the union type
	generic_type_t* type = calloc(1, sizeof(generic_type_t));

	//Store that this is a union
	type->type_class = TYPE_CLASS_UNION;

	//Save the mutability
	type->mutability = mutability;

	//The line number where this was created
	type->line_number = line_number;

	//Reserve the dynamic array as well
	type->internal_types.union_table = dynamic_array_alloc();

	//This is contiguous as well
	type->memory_layout_type = MEMORY_LAYOUT_TYPE_CONTIGUOUS;

	//Flag that this is anonymous
	type->is_anonymous = TRUE;

	//And give the type pointer back
	return type;
}


/**
 * Get the type that a given function's elaborative parameter "elaborates"
 * If someone mistakenly calls this with a function that doesn't have
 * an elaborative param we return NULL
 */
generic_type_t* get_elaborated_type(function_type_t* signature){
	//We don't have one so give nothing back
	if(signature->contains_elaborative_stack_param == FALSE){
		return NULL;
	}

	//It's always the very last parameter
	int32_t last_index = signature->function_parameters.current_index - 1;
	generic_type_t* elaborative_type = dynamic_array_get_at(&(signature->function_parameters), last_index);

	//Give back what it elaborates, not the type itself
	return elaborative_type->internal_types.elaborates;
}


/**
 * Does this struct contain said member? Return the variable if yes, NULL if not
 */
void* get_struct_member(generic_type_t* structure, char* name){
	//The current variable that we have
	symtab_variable_record_t* var;

	//Extract for convenience
	dynamic_array_t struct_table = structure->internal_types.struct_table;

	//Run through everything here
	for(int32_t i = 0; i < struct_table.current_index; i++){
		//Grab the variable out
		var = dynamic_array_get_at(&struct_table, i);

		//Now we'll do a simple comparison. If they match, we're set
		if(strcmp(var->var_name.string, name) == 0){
			//Return the whole record if we find it
			return var;
		}
	}

	//Otherwise if we get down here, it didn't work
	return NULL;
}


/**
 * Get the struct member at a given index. If the index is out of bounds
 * then we will return NULL
 */
void* get_struct_member_at_index(generic_type_t* structure, int32_t index){
	//Can't get this out
	if(structure->internal_types.struct_table.current_index <= index){
		return NULL;
	}

	return dynamic_array_get_at(&(structure->internal_types.struct_table), index);
}


/**
 * Does this union contain said member? Return the variable if yes, NULL if not
 */
void* get_union_member(generic_type_t* union_type, char* name){
	//The current variable that we have
	symtab_variable_record_t* var;

	//Extract for convenience
	dynamic_array_t union_table = union_type->internal_types.union_table;

	//Run through everything here
	for(int32_t i = 0; i < union_table.current_index; i++){
		//Grab the variable out
		var = dynamic_array_get_at(&union_table, i);

		//Now we'll do a simple comparison. If they match, we're set
		if(strcmp(var->var_name.string, name) == 0){
			//Return the whole record if we find it
			return var;
		}
	}

	//Otherwise if we get down here, it didn't work
	return NULL;
}


/**
 * Add a value to a struct type. The void* here is a 
 * symtab variable record
 *
 * For alignment, it is important to note that we only ever align by primitive data type
 * sizes. The largest an internal alignment can be is by 8
 */
void add_struct_member(generic_type_t* type, void* member_var){
	//Grab references for convenience
	symtab_variable_record_t* var = member_var;
	generic_type_t* member_type = var->type_defined_as;

	//Get the type that we are aligning by
	generic_type_t* aligning_by_type = get_base_alignment_type(member_type);

	//Mark that this is a struct member
	var->membership = STRUCT_MEMBER;

	//If this is the very first one, then we'll 
	if(type->internal_types.struct_table.current_index == 0){
		//This one's offset is 0
		var->struct_offset = 0;

		//Add the variable into the table
		dynamic_array_add(&(type->internal_types.struct_table), var);

		//Increment the size by the amount of the type
		type->type_size += member_type->type_size;

		//The largest member size here is the alignment of the biggest type
		type->internal_values.largest_member_type = aligning_by_type;

		//Hop out here
		return;
	}

	/**
	 * If this is larger than the largest type, then it becomes our largest member type. Remember
	 * that all structs need to have their start and end addresses aligned to a multiple of the largest
	 * member type
	 */
	if(aligning_by_type->type_size > type->internal_values.largest_member_type->type_size){
		type->internal_values.largest_member_type = aligning_by_type;
	}

	/**
	 * Let's now see where the ending address of the struct is. We can find
	 * this ending dress by calculating the offset of the latest field plus
	 * the size of the latest variable
	 */
	symtab_variable_record_t* prior_variable = dynamic_array_get_at(&(type->internal_types.struct_table), type->internal_types.struct_table.current_index - 1);

	//And the offset of this entry
	u_int32_t offset = prior_variable->struct_offset;
	
	//The current ending address is the offset of the last variable plus its size
	u_int32_t current_end = offset + prior_variable->type_defined_as->type_size;

	//By default assume we need no padding and that our offset is the current end
	u_int32_t needed_padding = 0;
	u_int32_t new_offset = current_end;

	/**
	 * Only go through this if we need to align. If we don't then
	 * we leave this be
	 */
	if(current_end % aligning_by_type->type_size != 0){
		/**
		 * For struct alignment, we need to ensure that the starting address of the
		 * new member is a multiple of the alignable type size of that member. We
		 * will achieve this by first rounding down to the next smallest multiple
		 * of that member, and then adding the member size to round back up
		 */
		u_int32_t round_down = current_end - (current_end % aligning_by_type->type_size);
		new_offset = round_down + aligning_by_type->type_size;

		//However many bytes of padding that we needed
		needed_padding = new_offset - current_end;
	}

	//The offset for this guy is whatever we rounded up to
	var->struct_offset = new_offset;

	//Increment the size by the amount of the type and the padding we're adding in
	type->type_size += member_type->type_size + needed_padding;

	//Add the variable into the table
	dynamic_array_add(&(type->internal_types.struct_table), var);
}


/**
 * Finalize the construct alignment. This should only be invoked 
 * when we're done processing members
 *
 * The struct's end address needs to be a multiple of the size
 * of it's largest field. We keep track of the largest field
 * throughout the entirety of construction, so this should be easy
 *
 * We mandate that the struct's end address must at least be even
 */
void finalize_struct_alignment(generic_type_t* type){
	//Grab the type size and the alignable type size
	u_int32_t type_size = type->type_size;
	u_int32_t alignable_type_size = type->internal_values.largest_member_type->type_size;

	/**
	 * If the alignable type size is less than 2 somehow, we will
	 * force it to be 2. We cannot have structs with odd numbered
	 * ending addresses
	 */
	if(alignable_type_size < 2){
		alignable_type_size = 2;
	}

	/**
	 * If the size is already a multiple of the alignable type size,
	 * then we can stop here and leave
	 */
	if(type_size % alignable_type_size == 0){
		return;
	}

	/**
	 * For our rounding - first round down to the smaller multiple
	 * of the alignable type size - then add the alignable type size
	 * onto the struct itself
	 */
	u_int64_t round_down = type_size - (type_size % alignable_type_size);
	u_int64_t round_up = round_down + alignable_type_size;

	//Update the type size with the next larger multiple of the alignable type size
	type->type_size = round_up;
}


/**
 * Add a value to an enumeration's list of values
 */
u_int8_t add_enum_member(generic_type_t* enum_type, void* enum_member, u_int8_t user_defined_values){
	//For the type system
	symtab_variable_record_t* enum_variable = enum_member;

	//Grab the value out for ease of use
	int32_t enum_member_value = enum_variable->enum_member_value;

	//Flag what this is
	enum_variable->membership = ENUM_MEMBER;

	/**
	 * Are we using user-defined enum values? If so, we need to check for duplicates
	 * that already exist in the list
	 */
	if(user_defined_values == TRUE){
		//Extract the enum member's actual value
		for(int32_t i = 0; i < enum_type->internal_types.enumeration_table.current_index; i++){
			//Grab the variable out
			symtab_variable_record_t* variable = dynamic_array_get_at(&(enum_type->internal_types.enumeration_table), i);

			//If these 2 equal, we fail out
			if(variable->enum_member_value == enum_member_value){
				return FAILURE;
			}
		}
	}

	//Update the values for the min and max enum values
	if(enum_member_value < enum_type->min_enum_value){
		enum_type->min_enum_value = enum_member_value;
	}

	//Update the max too
	if(enum_member_value > enum_type->max_enum_value){
		enum_type->max_enum_value = enum_member_value;
	}

	//Just throw the member in
	dynamic_array_add(&(enum_type->internal_types.enumeration_table), enum_member);

	//The enum variable's type is the enum member
	enum_variable->type_defined_as = enum_type;

	//All went well
	return SUCCESS;
}


/**
 * Add a value into the union's list of members
 */
u_int8_t add_union_member(generic_type_t* union_type, void* member_var){
	//Let's extract the union member and variable record for convenience
	symtab_variable_record_t* record = member_var;

	//Flag what this is
	record->membership = UNION_MEMBER;

	//Add this in
	dynamic_array_add(&(union_type->internal_types.union_table), member_var);

	//Get the type that we're aligning by here
	generic_type_t* aligning_by_type = get_base_alignment_type(record->type_defined_as);

	/**
	 * If we are adding the very first thing here, record it as our largest member
	 * type
	 */
	if(union_type->internal_values.largest_member_type == NULL){
		union_type->internal_values.largest_member_type = aligning_by_type;

	/**
	 * Otherwise if the largest member type is already defined but it's smaller
	 * than what we're adding down here, we need to update it
	 */
	} else if(union_type->internal_values.largest_member_type->type_size < aligning_by_type->type_size){
		union_type->internal_values.largest_member_type = aligning_by_type;
	}

	/**
	 * If the size of this value is larger than the total size, we need to reassign
	 * the total size to this. Union types are always as large as their largest memeber
	 */
	if(record->type_defined_as->type_size > union_type->type_size){
		union_type->type_size = record->type_defined_as->type_size;
	}

	//All went well
	return SUCCESS;
}


/**
 * Finalize the alignment of the union. This finalization step guarantees
 * that the union ends up with an address that is at least a multiple of 2
 */
void finalize_union_alignment(generic_type_t* type){
	//Get the size of the union
	u_int32_t type_size = type->type_size;
	u_int32_t alignable_type_size = get_base_alignment_type(type->internal_values.largest_member_type)->type_size;

	/**
	 * If the alignable type size is less than 2 somehow, we will
	 * force it to be 2. We cannot have structs with odd numbered
	 * ending addresses
	 */
	if(alignable_type_size < 2){
		alignable_type_size = 2;
	}

	/**
	 * If there's no need to align then we will leave
	 */
	if(type_size % alignable_type_size == 0){
		return;
	}

	/**
	 * For our rounding - first round down to the smaller multiple
	 * of the alignable type size - then add the alignable type size
	 * onto the struct itself
	 */
	u_int64_t round_down = type_size - (type_size % alignable_type_size);
	u_int64_t round_up = round_down + alignable_type_size;

	//Update the type size with the next larger multiple of the alignable type size
	type->type_size = round_up;
}


/**
 * Print the full name of a type *into* the char buffer that
 * is provided
 */
void print_full_type_name(generic_type_t* type, char* name){
	//Mutability printing
	if(type->mutability == MUTABLE){
		sprintf(name, "mut ");
	}

	//Then throw the generated name in there
	sprintf(name, "%s", type->type_name.string);
}


/**
 * Dynamically allocate and create an aliased type
 */
generic_type_t* create_aliased_type(char* name, generic_type_t* aliased_type, u_int32_t line_number, mutability_type_t mutability){
	generic_type_t* type = calloc(1, sizeof(generic_type_t));

	//Assign the class
	type->type_class = TYPE_CLASS_ALIAS;
	
	//Where is the declaration?
	type->line_number = line_number;

	//Create the name
	type->type_name = dynamic_string_alloc();
	dynamic_string_set(&(type->type_name), name);

	//Assign the mutability
	type->mutability = mutability;

	//Store this reference in here
	type->internal_types.aliased_type = aliased_type;

	return type;
}


/**
 * Dynamically allocate and create a function pointer type
 */
generic_type_t* create_function_pointer_type(visibilty_type_t visibility, u_int8_t is_inlined, u_int32_t line_number, u_int8_t raises_errors, mutability_type_t mutability){
	//First allocate the parent
	generic_type_t* type = calloc(1, sizeof(generic_type_t));

	//Assign the class & line number
	type->type_class = TYPE_CLASS_FUNCTION_SIGNATURE;
	type->line_number = line_number;

	//Is this type mutable or not?
	type->mutability = mutability;

	//Now we need to create the internal function pointer type
	type->internal_types.function_type = calloc(1, sizeof(function_type_t));

	//Does this raise any errors?
	type->internal_types.function_type->raises_errors = raises_errors;

	//Allocate space for the parameters
	type->internal_types.function_type->function_parameters = dynamic_array_alloc();

	//Store the visibility of the type
	type->internal_types.function_type->visibility = visibility;

	//Store the inlined status too
	type->internal_types.function_type->is_inlined = is_inlined;

	//These are always 8 bytes
	type->type_size = 8;

	//These are always complete by default
	type->type_complete = TRUE;

	//And give the type back
	return type;
}


/**
 * Handle all of the bookkeeping needed when adding a return value to a function type. This includes
 * the is_void_type flag, as well as anything that needs to happen if we are returning a stack
 * passed return value
 */
void add_return_type_to_signature(generic_type_t* function_signature, generic_type_t* return_type){
	//Use the internal type for convenience
	function_type_t* signature = function_signature->internal_types.function_type;

	//If we've already added it then we're good to just move along
	if(signature->return_type != NULL){
		return;
	}

	//Flag whether or not it returns void and store the type
	signature->returns_void = IS_VOID_TYPE(return_type);
	signature->return_type = return_type;

	switch(return_type->type_class){
		/**
		 * Struct and union types are *always* returned by copy. To 
		 * represent a returned-by-copy value, the caller will always 
		 * provide a pointer to the memory region where the value
		 * will be copied to in the *caller's* stack frame. The
		 * memory management is the *sole* responsibility of the
		 * caller. We will flag that this function signature is going
		 * to return by copy here
		 */
		case TYPE_CLASS_STRUCT:
		case TYPE_CLASS_UNION:
			signature->returns_by_copy = TRUE;

			/**
			 * If we're already on the edge with stack params and we
			 * have to add one more, we now do have stack params. Remember
			 * that a return-by-copy value always has the address to write
			 * to passed in via %rdi
			 */
			if(signature->general_purpose_param_count == MAX_GP_REGISTER_PASSED_PARAMS){
				//This now *does* contain stack params, we pushed it over the edge
				signature->contains_stack_params = TRUE;
			}

			//Bump this up - one more GP param
			signature->general_purpose_param_count++;

			break;
			
		//Anything else we don't care - do nothing
		default:
			break;
	}
}


/**
 * Compute the operand type for a logical and/or operation. We perform floating point
 * coercion here.
 */
generic_type_t* get_operand_type_for_logical_operation(void* symtab, generic_type_t* type_a, generic_type_t* type_b){
	generic_type_t* a = type_a;
	generic_type_t* b = type_b;

	/**
	 * Extract out enum types now and use their underlying
	 * integer type instead
	 */
	if(a->type_class == TYPE_CLASS_ENUMERATED){
		a = a->internal_values.enum_integer_type;
	}

	if(b->type_class == TYPE_CLASS_ENUMERATED){
		b = b->internal_values.enum_integer_type;
	}

	//Perform any floating point coercion first
	handle_floating_point_coercion(symtab, &a, &b);

	//Widen it
	basic_type_widening_type_coercion(symtab, &a, &b);

	//Now do the signedness coercion
	basic_type_signedness_coercion(symtab, &a, &b);

	//Give back whatever we got
	return a;
}


/**
 * Compute the operand type for a relational operation. We perform floating point
 * and signedness coercion here.
 */
generic_type_t* get_operand_type_for_relational_operation(void* symtab, generic_type_t* type_a, generic_type_t* type_b){
	generic_type_t* a = type_a;
	generic_type_t* b = type_b;

	/**
	 * Extract out enum types now and use their underlying
	 * integer type instead
	 */
	if(a->type_class == TYPE_CLASS_ENUMERATED){
		a = a->internal_values.enum_integer_type;
	}

	if(b->type_class == TYPE_CLASS_ENUMERATED){
		b = b->internal_values.enum_integer_type;
	}

	//Perform any floating point coercion first
	handle_floating_point_coercion(symtab, &a, &b);

	//Widen it
	basic_type_widening_type_coercion(symtab, &a, &b);

	//Now do the signedness coercion
	basic_type_signedness_coercion(symtab, &a, &b);

	//Give back whatever we got
	return a;
}


/**
 * Add a function's parameter in
 */
void add_parameter_to_function_type(generic_type_t* function_type, generic_type_t* parameter){
	//Extract this for convenience
	function_type_t* internal_type = function_type->internal_types.function_type;

	/**
	 * Based on what kind of parameter we have here, we may need to flag
	 * this function as having stack passed or elaborative parameters.
	 */
	switch(parameter->type_class){
		/**
		 * Special case - handle adding if we have an elaborative param
		 */
		case TYPE_CLASS_ELABORATIVE:
			//Flag that we do have stack params
			internal_type->contains_stack_params = TRUE;

			//Very important - we need to flag that we also have an elaborative stack param here
			internal_type->contains_elaborative_stack_param = TRUE;

			//Add this into the dynamic array
			dynamic_array_add(&(internal_type->function_parameters), parameter);

			return;

		/**
		 * Structs and unions - *not struct/union pionters*, require stack
		 * space because we are assuming that the user is attempting to do a
		 * copy assignment for this
		 */
		case TYPE_CLASS_STRUCT:
		case TYPE_CLASS_UNION:
			//Flag that we have stack params
			internal_type->contains_stack_params = TRUE;

			//These are passed by copy so bump it
			internal_type->pass_by_copy_param_count++;

			//Add this into the dynamic array
			dynamic_array_add(&(internal_type->function_parameters), parameter);

			return;

		/**
		 * Everything else falls under this category and is treated normally. There is
		 * no copy assignment for arrays, arrays as function parameters decay to pointers
		 */
		default:
			//Let's up our counts for parameter types before we add this in
			if(IS_FLOATING_POINT(parameter) == FALSE){
				internal_type->general_purpose_param_count++;

				//If we have more than 6 that's stack params
				if(internal_type->general_purpose_param_count > MAX_GP_REGISTER_PASSED_PARAMS){
					internal_type->contains_stack_params = TRUE;
				}

			} else {
				internal_type->SSE_param_count++;

				//If we have more than 6 that's stack params
				if(internal_type->SSE_param_count > MAX_SSE_REGISTER_PASSED_PARAMS){
					internal_type->contains_stack_params = TRUE;
				}
			}

			//Add this into the dynamic array
			dynamic_array_add(&(internal_type->function_parameters), parameter);
			
			return;
	}
}


/**
 * Determine if a type is an integer or not
 */
u_int8_t is_integer_type(generic_type_t* type){
	//Always dealias first
	type = dealias_type(type);

	//We must have a basic type for it to be signed
	if(type->type_class != TYPE_CLASS_BASIC){
		//By default everything else(addresses, etc) is not signed
		return FALSE;
	}

	//If we get here there's a chance it could be signed
	ollie_token_t basic_type_token = type->basic_type_token;

	switch(basic_type_token){
		case CHAR:
		case BOOL:
		case I8:
		case U8:
		case I16:
		case U16:
		case I32:
		case U32:
		case I64:
		case U64:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Is a type signed?
 */
u_int8_t is_type_signed(generic_type_t* type){
	//Call the dealiaser to be sure
	type = dealias_type(type);

	/**
	 * If this is an enumerated type we need to extract the internal integer
	 * type to determine signedness
	 */
	if(type->type_class == TYPE_CLASS_ENUMERATED){
		type = type->internal_values.enum_integer_type;
	}

	//We must have a basic type for it to be signed
	if(type->type_class != TYPE_CLASS_BASIC){
		//By default everything else(addresses, etc) is not signed
		return FALSE;
	}

	//If we get here there's a chance it could be signed
	ollie_token_t basic_type_token = type->basic_type_token;

	switch(basic_type_token){
		case I8:
		case I16:
		case I32:
		case I64:
		case F32:
		case F64:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Select the size based only on a type
 */
variable_size_t get_type_size(generic_type_t* type){
	//Always dealias the type to make sure we're using the real one
	type = dealias_type(type);

	//What the size will be
	variable_size_t size;

	switch(type->type_class){
		//Probably the most common option
		case TYPE_CLASS_BASIC:
			//Switch based on this
			switch (type->basic_type_token) {
				case U8:
				case I8:
				case CHAR:
				case BOOL:
					size = BYTE;
					break;

				case U16:
				case I16:
					size = WORD;
					break;

				//These are 32 bit(double word)
				case I32:
				case U32:
					size = DOUBLE_WORD;
					break;

				//This is single precision
				case F32:
					size = SINGLE_PRECISION;
					break;

				//This is double precision
				case F64:
					size = DOUBLE_PRECISION;
					break;

				/**
				 * An F128 is an internal classification only for a double
				 * quad word. This is a 16 byte type
				 */
				case F128:
					size = DOUBLE_QUAD_WORD;
					break;

				//These are all quad word(64 bit)
				case U64:
				case I64:
					size = QUAD_WORD;
					break;
			
				//We shouldn't get here
				default:
					break;
			}

			break;

		//Enumerated types are 32 bits for convenience
		case TYPE_CLASS_ENUMERATED:
			//An enum is just an integer type, so we can just use the internal type for a size
			size = get_type_size(type->internal_values.enum_integer_type);
			break;

		//These are always 64 bits
		case TYPE_CLASS_POINTER:
		case TYPE_CLASS_ARRAY:
		case TYPE_CLASS_STRUCT:
		case TYPE_CLASS_FUNCTION_SIGNATURE:
		case TYPE_CLASS_ALIAS:
		case TYPE_CLASS_UNION:
			size = QUAD_WORD;
			break;

		//Default is also quad word
		default:
			size = QUAD_WORD;
			break;
	}


	//Give it back
	return size;
}


/**
 * Generate the full name for the function pointer type
 */
void generate_function_pointer_type_name(generic_type_t* function_pointer_type){
	//Reserve this for variable printing
	char var_string[MAX_IDENT_LENGTH];

	//Allocate the type name
	function_pointer_type->type_name =  dynamic_string_alloc();

	//Extract this out
	function_type_t* function_type = function_pointer_type->internal_types.function_type;

	//Initially add the appropriate fn or fn! name
	if(function_type->raises_errors == FALSE){
		dynamic_string_set(&(function_pointer_type->type_name), "fn(");
	} else {
		dynamic_string_set(&(function_pointer_type->type_name), "fn!(");
	}

	//Store this for our uses
	int32_t num_params = function_type->function_parameters.current_index;

	//Run through all of our parameters
	for(int32_t i = 0; i < num_params; i++){
		//Extract the parameter type
		generic_type_t* paramter_type = dynamic_array_get_at(&(function_type->function_parameters), i);

		//We'll need to generate the mut value if we do or don't have it
		if(paramter_type->mutability == MUTABLE){
			sprintf(var_string, "mut %s", paramter_type->type_name.string);
		} else {
			//First put this into the buffer string
			sprintf(var_string, "%s", paramter_type->type_name.string);
		}

		//Then concatenate
		dynamic_string_concatenate(&(function_pointer_type->type_name), var_string);

		//Add the comma in if need be
		if(i != num_params - 1){
			//Then concatenate
			dynamic_string_concatenate(&(function_pointer_type->type_name), ", ");
		}
	}

	//If the return type is mutable, we need to generate the mut keyword on it
	if(function_type->return_type->mutability == MUTABLE){
		//First print this to the buffer
		sprintf(var_string, ") -> mut %s", function_type->return_type->type_name.string);
	} else {
		//First print this to the buffer
		sprintf(var_string, ") -> %s", function_type->return_type->type_name.string);
	}

	//Concatenate the var string in
	dynamic_string_concatenate(&(function_pointer_type->type_name), var_string);

	//Get the count
	int32_t num_errors_to_raise = function_type->potential_errors.current_index;

	//If we have potential errors that we raise, we'll add that now
	if(num_errors_to_raise != 0){
		dynamic_string_concatenate(&(function_pointer_type->type_name), " raises (");

		//Run through them all
		for(int32_t i = 0; i < num_errors_to_raise; i++){
			//Get it out
			generic_type_t* error_type = dynamic_array_get_at(&function_type->potential_errors, i);

			//Add it in
			sprintf(var_string, "%s", error_type->type_name.string);

			//Concatenate this in
			dynamic_string_concatenate(&(function_pointer_type->type_name), var_string);

			//Add comma where needed
			if(i != num_errors_to_raise - 1){
				dynamic_string_concatenate(&(function_pointer_type->type_name), ", ");
			}
		}

		//Concatenate the var string in
		dynamic_string_concatenate(&(function_pointer_type->type_name), ")");
	}
}


/**
 * Generate a failure message for when the "types_assignable" call fails
 *
 * This will also go through and try to create a more helpful error 
 */
void generate_types_assignable_failure_message(char* info, generic_type_t* source_type, generic_type_t* destination_type){
	/**
	 * For function pointers if this happened it's an invalid attempt to use an overload so display that
	 */
	if(destination_type->type_class == TYPE_CLASS_FUNCTION_SIGNATURE && source_type->type_class == TYPE_CLASS_FUNCTION_SIGNATURE){
		sprintf(info, "Invalid attempt to use function overload");
		return;
	}

	char* source_layout = source_type->memory_layout_type == MEMORY_LAYOUT_TYPE_CONTIGUOUS ? "Contiguous" : "Non-contiguous";
	char* dest_layout = destination_type->memory_layout_type == MEMORY_LAYOUT_TYPE_CONTIGUOUS ? "contiguous" : "non-contiguous";

	//If this is the region why, then we'll print out a special message
	if(destination_type->memory_layout_type != source_type->memory_layout_type){
		//Print into the buffer
		sprintf(info, "%s Type \"%s\" cannot be assigned to incompatible %s type \"%s\"",
				source_layout,
				get_full_type_name_from_type(source_type),
				dest_layout,
				get_full_type_name_from_type(destination_type));
	} else {
		//Print into the buffer
		sprintf(info, "Type \"%s\" cannot be assigned to incompatible type \"%s\"",
				get_full_type_name_from_type(source_type),
				get_full_type_name_from_type(destination_type));
	}
}


/**
 * Is this type equivalent to a char**? This is used
 * exclusively for main function validation
 */
u_int8_t is_type_string_array(generic_type_t* type){
	//Grab the first level
	generic_type_t* first_level = dealias_type(type);

	//If it isn't a pointer, we fail out
	if(first_level->type_class != TYPE_CLASS_POINTER){
		return FALSE;
	}

	//Now we go one level deeper
	generic_type_t* second_level = dealias_type(first_level->internal_types.points_to);

	//If it isn't a pointer, we fail out
	if(second_level->type_class != TYPE_CLASS_POINTER){
		return FALSE;
	}

	//Now we get to the base type
	generic_type_t* base_type = dealias_type(second_level->internal_types.points_to);

	//If this isn't a char, we fail
	if(base_type->type_class != TYPE_CLASS_BASIC || base_type->basic_type_token != CHAR){
		return FALSE;
	}

	//If we make it here, we know we have char**
	return TRUE;
}


/**
 * This function will completely strip away any aliasing and return the raw type 
 * that we have underneath
 */
generic_type_t* dealias_type(generic_type_t* type){
	//Grab a cursor of sorts
	generic_type_t* raw_type = type;

	//So long as we keep having an alias
	while(raw_type->type_class == TYPE_CLASS_ALIAS){
		raw_type = raw_type->internal_types.aliased_type;
	}

	//Give the stripped down type back
	return raw_type;
}


/**
 * Perform a symbolic dereference of a type
 */
generic_type_t* dereference_type(generic_type_t* pointer_type){
	//We're only able to dereference pointers, references
	//and arrays
	switch(pointer_type->type_class){
		case TYPE_CLASS_POINTER:
			return pointer_type->internal_types.points_to;
		case TYPE_CLASS_ARRAY:
			return pointer_type->internal_types.member_type;
		default:
			printf("Fatal internal compiler error: attempt to dereference a non-pointer\n");
			exit(1);
	}
}


/**
 * Provide a way of destroying a type variable easily
*/
void type_dealloc(generic_type_t* type){
	//Free based on what type of type we have
	switch(type->type_class){
		case TYPE_CLASS_ENUMERATED:
			dynamic_array_dealloc(&(type->internal_types.enumeration_table));
			break;
		case TYPE_CLASS_FUNCTION_SIGNATURE:
			//Deallocate the parameters
			dynamic_array_dealloc(&(type->internal_types.function_type->function_parameters));
			//Free the overall type
			free(type->internal_types.function_type);
			break;
		//For this one we can deallocate the struct table
		case TYPE_CLASS_STRUCT:
			dynamic_array_dealloc(&(type->internal_types.struct_table));
			break;
		case TYPE_CLASS_UNION:
			dynamic_array_dealloc(&(type->internal_types.union_table));
			break;
		default:
			break;
	}

	//Destroy the internal type name
	dynamic_string_dealloc(&(type->type_name));

	//Finally just free the overall pointer
	free(type);
}
