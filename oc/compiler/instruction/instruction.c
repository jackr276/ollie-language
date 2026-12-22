/**
 * Author: Jack Robbins
 *
 * This is the implementation file for the three_address_code header file
*/

#include "instruction.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include "../utils/basic_block/basic_block.h"
#include "../utils/dynamic_string/dynamic_string.h"
#include "../utils/constants.h"


//======================= Utility macros ===================
/**
 * Let's determine if a value is a positive power of 2.
 * Here's how this will work. In binary, powers of 2 look like:
 * 0010
 * 0100
 * 1000
 * ....
 *
 * In other words, they have exactly 1 on bit that is not in the LSB position
 *
 * Here's an example: 5 = 0101, so 5-1 = 0100
 *
 * 0101 & (0100) = 0100 which is 4, not 0
 *
 * How about 8?
 * 8 is 1000
 * 8 - 1 = 0111
 *
 * 1000 & 0111 = 0, so 8 is a power of 2
 *
 * Therefore, the formula we will use is value & (value - 1) == 0
 */
#define IS_SIGNED_POWER_OF_2(value)\
	(((value > 0) && ((value & (value - 1)) == 0)) ? TRUE : FALSE)

#define IS_UNSIGNED_POWER_OF_2(value)\
	(((value & (value - 1)) == 0) ? TRUE : FALSE)

//======================= Utility macros ===================

//The atomically increasing variable ID
static int32_t current_variable_id = 0;

/**
 * A helper function that converts a variable type to a string for debugging
 */
const char* variable_type_to_string(variable_type_t type){
	switch(type){
		case VARIABLE_TYPE_FUNCTION_ADDRESS:
			return "VARIABLE_TYPE_FUNCTION_ADDRESS";
		case VARIABLE_TYPE_MEMORY_ADDRESS:
			return "VARIABLE_TYPE_MEMORY_ADDRESS";
		case VARIABLE_TYPE_TEMP:
			return "VARIABLE_TYPE_TEMP";
		case VARIABLE_TYPE_LOCAL_CONSTANT:
			return "VARIABLE_TYPE_LOCAL_CONSTANT";
		case VARIABLE_TYPE_NON_TEMP:
			return "VARIABLE_TYPE_NON_TEMP";
		case VARIABLE_TYPE_STACK_PARAM_MEMORY_ADDRESS:
			return "VARIABLE_TYPE_STACK_PARAM_MEMORY_ADDRESS";
		default:
			return "INVALID VARIABLE TYPE";
	}
}


/**
 * A debug function that converts an addressing mode to a human readable string
 */
const char* addressing_mode_to_string(memory_addressing_mode_t mode){
	switch(mode){
		case ADDRESSING_MODE_NONE:
			return "ADDRESSING_MODE_NONE";
		case ADDRESSING_MODE_OFFSET_ONLY:
			return "ADDRESSING_MODE_OFFSET_ONLY";
		case ADDRESSING_MODE_BASE_ADDRESS_ONLY:
			return "ADDRESSING_MODE_BASE_ADDRESS_ONLY";
		case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE:
			return "ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE";
		case ADDRESSING_MODE_REGISTERS_AND_OFFSET:
			return "ADDRESSING_MODE_REGISTERS_AND_OFFSET";
		case ADDRESSING_MODE_REGISTERS_AND_SCALE:
			return "ADDRESSING_MODE_REGISTERS_AND_SCALE";
		case ADDRESSING_MODE_REGISTERS_ONLY:
			return "ADDRESSING_MODE_REGISTERS_ONLY";
		case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE:
			return "ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE";
		case ADDRESSING_MODE_INDEX_AND_SCALE:
			return "ADDRESSING_MODE_INDEX_AND_SCALE";
		case ADDRESSING_MODE_RIP_RELATIVE:
			return "ADDRESSING_MODE_RIP_RELATIVE";
		case ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET:
			return "ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET";
		default:
			return "INVALID ADDRESSING MODE";
	}
}


/**
 * A helper function for our atomically increasing temp id
 */
int32_t get_next_variable_id(){
	return current_variable_id++;
}


/**
 * Simply extracts the current variable ID
 */
int32_t get_current_variable_id(){
	return current_variable_id;
}


/**
 * A helper function that will create a global variable for us
 */
global_variable_t* create_global_variable(symtab_variable_record_t* variable, three_addr_const_t* value){
	//Allocate it
	global_variable_t* var = calloc(1, sizeof(global_variable_t));

	//Copy these over
	var->variable = variable;
	//It never hurts to have a quick way to reference this
	var->variable_type = variable->type_defined_as;
	var->initializer_value.constant_value = value;

	//Give the var back
	return var;
}


/**
 * A simple helper function to determine if an operator is a comparison operator
 */
u_int8_t is_operator_relational_operator(ollie_token_t op){
	switch(op){
		case G_THAN:
		case L_THAN:
		case G_THAN_OR_EQ:
		case L_THAN_OR_EQ:
		case DOUBLE_EQUALS:
		case NOT_EQUALS:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Does operation generate truthful byte value
 *
 * This encompasses: >, >=, <, <=, !=, ==, ||, && because
 * they generate either a 0 or a 1
 */
u_int8_t does_operator_generate_truthful_byte_value(ollie_token_t op){
	switch(op){
		case G_THAN:
		case L_THAN:
		case G_THAN_OR_EQ:
		case L_THAN_OR_EQ:
		case DOUBLE_EQUALS:
		case NOT_EQUALS:
		case DOUBLE_AND:
		case DOUBLE_OR:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Is the given instruction a load operation or not?
 */
u_int8_t is_load_instruction(instruction_t* instruction){
	//Just to be safe here
	if(instruction == NULL){
		return FALSE;
	}

	//Run through all of our move operation types
	switch(instruction->instruction_type){
		case MOVQ:
		case MOVL:
		case MOVW:
		case MOVB:
		case MOVDQU:
		case MOVDQA:
		case MOVSBW:
		case MOVSBL:
		case MOVSBQ:
		case MOVSWL:
		case MOVSWQ:
		case MOVSLQ:
		case MOVZBW:
		case MOVZBL:
		case MOVZBQ:
		case MOVZWL:
		case MOVZWQ:
			//Only if it's a memory read
			if(instruction->memory_access_type == READ_FROM_MEMORY){
				return TRUE;
			}

			//Otherwise no
			return FALSE;

		//Otherwise no
		default:
			return FALSE;
	}
}


/**
 * Helper function to determine if an instruction is an assignment operation
 */
u_int8_t is_instruction_assignment_operation(instruction_t* instruction){
	//Speedup with NULL processing
	if(instruction == NULL){
		return FALSE;
	}

	//Switch based on class
	switch(instruction->statement_type){
		case THREE_ADDR_CODE_ASSN_STMT:
		case THREE_ADDR_CODE_ASSN_CONST_STMT:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Does a given operation overwrite it's source? Think add, subtract, etc
 */
u_int8_t is_destination_also_operand(instruction_t* instruction){
	switch(instruction->instruction_type){
		case ADDB:
		case ADDL:
		case ADDW:
		case ADDQ:
		case ADDSS:
		case ADDSD:
		case SUBB:
		case SUBW:
		case SUBL:
		case SUBQ:
		case SUBSS:
		case SUBSD:
		case IMULB:
		case IMULW:
		case IMULL:
		case IMULQ:
		case MULSS:
		case MULSD:
		case DIVSS:
		case DIVSD:
		case SHRW:
		case SHRB:
		case SHRL:
		case SHRQ:
		case SARB:
		case SARW:
		case SARQ:
		case SARL:
		case SALB:
		case SALW:
		case SALL:
		case SALQ:
		case SHLB:
		case SHLW:
		case SHLQ:
		case SHLL:
		case XORB:
		case XORW:
		case XORL:
		case XORQ:
		case XORPS:
		case XORPD:
		case ANDW:
		case ANDB:
		case ANDL:
		case ANDQ:
		case ORB:
		case ORW:
		case ORL:
		case ORQ:
		//Floating point comparisons do have their destination overwritten
		case CMPSS:
		case CMPSD:
		/**
		 * All conditional move instructions also in a way have their
		 * destinations as operands. If the conditional move does not
		 * take action, we can really think of something like a
		 * comvel %eax, %ecx as -> %ecx = %eax if equal else %ecx, so
		 * in reality this is a read as well
		 */
		case CMOVEW:
		case CMOVEL:
		case CMOVEQ:
		case CMOVNEW:
		case CMOVNEL:
		case CMOVNEQ:
		case CMOVGW:
		case CMOVGL:
		case CMOVGQ:
		case CMOVLW:
		case CMOVLL:
		case CMOVLQ:
		case CMOVGEW:
		case CMOVGEL:
		case CMOVGEQ:
		case CMOVLEW:
		case CMOVLEL:
		case CMOVLEQ:
		case CMOVZW:
		case CMOVZL:
		case CMOVZQ:
		case CMOVNZW:
		case CMOVNZL:
		case CMOVNZQ:
		case CMOVAW:
		case CMOVAL:
		case CMOVAQ:
		case CMOVAEW:
		case CMOVAEL:
		case CMOVAEQ:
		case CMOVBW:
		case CMOVBL:
		case CMOVBQ:
		case CMOVBEW:
		case CMOVBEL:
		case CMOVBEQ:
		case CMOVNPW:
		case CMOVNPL:
		case CMOVNPQ:
		case CMOVPW:
		case CMOVPL:
		case CMOVPQ:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Is this an unsigned multiplication instruction?
 */
u_int8_t is_unsigned_multplication_instruction(instruction_t* instruction){
	//Just in case
	if(instruction == NULL){
		return FALSE;
	}

	switch(instruction->instruction_type){
		case MULB:
		case MULW:
		case MULL:
		case MULQ:
			return TRUE;
		default:
			return FALSE;
	}
}


/**
 * Is this constant value 0?
 */
u_int8_t is_constant_value_zero(three_addr_const_t* constant){
	switch(constant->const_type){
		case INT_CONST:
		case INT_CONST_FORCE_U:
			if(constant->constant_value.unsigned_integer_constant == 0){
				return TRUE;
			}
			return FALSE;

		case LONG_CONST:
		case LONG_CONST_FORCE_U:
			if(constant->constant_value.unsigned_long_constant == 0){
				return TRUE;
			}
			return FALSE;

		case SHORT_CONST:
		case SHORT_CONST_FORCE_U:
			if(constant->constant_value.unsigned_short_constant == 0){
				return TRUE;
			}
			return FALSE;

		case BYTE_CONST:
		case BYTE_CONST_FORCE_U:
			if(constant->constant_value.unsigned_byte_constant == 0){
				return TRUE;
			}
			return FALSE;

		case CHAR_CONST:
			if(constant->constant_value.char_constant == 0){
				return TRUE;
			}
			return FALSE;

		//By default just return false
		default:
			return FALSE;
	}
}


/**
 * Is this constant a multiple of the given value n
 */
u_int8_t is_constant_value_multiple_of_n(three_addr_const_t* constant, u_int64_t n){
	switch(constant->const_type){
		case INT_CONST:
			return constant->constant_value.signed_integer_constant % n == (int64_t)0 ? TRUE : FALSE;

		case INT_CONST_FORCE_U:
			return constant->constant_value.unsigned_integer_constant % n == 0 ? TRUE : FALSE;

		case LONG_CONST:
			return constant->constant_value.signed_long_constant % n == (int64_t)0 ? TRUE : FALSE;

		case LONG_CONST_FORCE_U:
			return constant->constant_value.unsigned_long_constant % n == 0 ? TRUE : FALSE;

		case SHORT_CONST:
			return constant->constant_value.signed_short_constant % (int64_t)n == 0 ? TRUE : FALSE;

		case SHORT_CONST_FORCE_U:
			return constant->constant_value.signed_short_constant % n == 0 ? TRUE : FALSE;

		case BYTE_CONST:
			return constant->constant_value.signed_byte_constant % (int64_t)n == 0 ? TRUE : FALSE;

		case BYTE_CONST_FORCE_U:
			return constant->constant_value.unsigned_byte_constant % n == 0 ? TRUE : FALSE;

		case CHAR_CONST:
			return constant->constant_value.char_constant % n == 0 ? TRUE : FALSE;

		//By default just return false
		default:
			return FALSE;
	}
}


/**
 * Is this constant value positive?
 */
u_int8_t is_constant_value_positive(three_addr_const_t* constant){
	switch(constant->const_type){
		case INT_CONST:
			if(constant->constant_value.signed_integer_constant > 0){
				return TRUE;
			}

			return FALSE;

		case INT_CONST_FORCE_U:
			if(constant->constant_value.unsigned_integer_constant > 0){
				return TRUE;
			}

			return FALSE;


		case LONG_CONST:
			if(constant->constant_value.signed_long_constant > 0){
				return TRUE;
			}

			return FALSE;

		case LONG_CONST_FORCE_U:
			if(constant->constant_value.unsigned_long_constant > 0){
				return TRUE;
			}

			return FALSE;

		case SHORT_CONST:
			if(constant->constant_value.signed_short_constant > 0){
				return TRUE;
			}
			return FALSE;

		case SHORT_CONST_FORCE_U:
			if(constant->constant_value.unsigned_short_constant > 0){
				return TRUE;
			}
			return FALSE;

		case BYTE_CONST:
			if(constant->constant_value.signed_byte_constant > 0){
				return TRUE;
			}
			return FALSE;

		case BYTE_CONST_FORCE_U:
			if(constant->constant_value.unsigned_byte_constant > 0){
				return TRUE;
			}
			return FALSE;

		case CHAR_CONST:
			if(constant->constant_value.char_constant > 0){
				return TRUE;
			}
			return FALSE;

		//By default just return false
		default:
			return FALSE;
	}
}


/**
 * Is this constant value 1?
 */
u_int8_t is_constant_value_one(three_addr_const_t* constant){
	switch(constant->const_type){
		case INT_CONST:
		case INT_CONST_FORCE_U:
			if(constant->constant_value.unsigned_integer_constant == 1){
				return TRUE;
			}
			return FALSE;

		case LONG_CONST:
		case LONG_CONST_FORCE_U:
			if(constant->constant_value.unsigned_long_constant == 1){
				return TRUE;
			}
			return FALSE;

		case SHORT_CONST:
		case SHORT_CONST_FORCE_U:
			if(constant->constant_value.unsigned_short_constant == 1){
				return TRUE;
			}
			return FALSE;

		case BYTE_CONST:
		case BYTE_CONST_FORCE_U:
			if(constant->constant_value.unsigned_byte_constant == 1){
				return TRUE;
			}
			return FALSE;

		case CHAR_CONST:
			if(constant->constant_value.char_constant == 1){
				return TRUE;
			}
			return FALSE;

		//By default just return false
		default:
			return FALSE;
	}
}

/**
 * Is this constant a power of 2? We mainly rely on the helper above to do this
 */
u_int8_t is_constant_power_of_2(three_addr_const_t* constant){
	switch(constant->const_type){
		case BYTE_CONST:
			return IS_SIGNED_POWER_OF_2(constant->constant_value.signed_byte_constant);

		case BYTE_CONST_FORCE_U:
			return IS_UNSIGNED_POWER_OF_2(constant->constant_value.unsigned_byte_constant);

		case SHORT_CONST:
			return IS_SIGNED_POWER_OF_2(constant->constant_value.signed_short_constant);
			
		case SHORT_CONST_FORCE_U:
			return IS_UNSIGNED_POWER_OF_2(constant->constant_value.unsigned_short_constant);

		case INT_CONST:
			return IS_SIGNED_POWER_OF_2(constant->constant_value.signed_integer_constant);

		case INT_CONST_FORCE_U:
			return IS_UNSIGNED_POWER_OF_2(constant->constant_value.unsigned_integer_constant);

		case LONG_CONST:
			return IS_SIGNED_POWER_OF_2(constant->constant_value.signed_long_constant);

		case LONG_CONST_FORCE_U:
			return IS_UNSIGNED_POWER_OF_2(constant->constant_value.unsigned_long_constant);

		//Chars are always unsigned
		case CHAR_CONST:
			return IS_UNSIGNED_POWER_OF_2(constant->constant_value.char_constant);

		//By default just return false
		default:
			return FALSE;
	}
}


/**
 * Is this constant a power of 2 that is lea compatible(1, 2, 4, 8)?
 *
 * This is used specifically for lea computations and determining whether
 * certain multiplies are eligible
 */
u_int8_t is_constant_lea_compatible_power_of_2(three_addr_const_t* constant){
	//For holding the expanded constant value
	int64_t constant_value_expanded;

	//Extraction
	switch(constant->const_type){
		case BYTE_CONST:
			constant_value_expanded = constant->constant_value.signed_byte_constant; 
			break;

		case BYTE_CONST_FORCE_U:
			constant_value_expanded = constant->constant_value.unsigned_byte_constant;
			break;

		case SHORT_CONST:
			constant_value_expanded = constant->constant_value.signed_short_constant;
			break;

		case SHORT_CONST_FORCE_U:
			constant_value_expanded = constant->constant_value.unsigned_short_constant;
			break;

		case INT_CONST:
			constant_value_expanded = constant->constant_value.signed_integer_constant;
			break;

		case INT_CONST_FORCE_U:
			constant_value_expanded = constant->constant_value.unsigned_integer_constant;
			break;

		case LONG_CONST:
			constant_value_expanded = constant->constant_value.signed_long_constant;
			break;

		case LONG_CONST_FORCE_U:
			constant_value_expanded = constant->constant_value.unsigned_long_constant;
			break;

		//Chars are always unsigned
		case CHAR_CONST:
			constant_value_expanded = constant->constant_value.char_constant;
			break;

		//If we get here it's a definite no
		default:
			return FALSE;
	}

	//In order to work for lea, the constant must be one of: 1, 2, 4, 8. Anything
	//else is incompatible
	switch(constant_value_expanded){
		//The only acceptable values
		case 1:
		case 2:
		case 4:
		case 8:
			return TRUE;
		//Everything else is a no
		default:
			return FALSE;
	}
}


/**
 * Is this operation a pure copy? In other words, is it a move instruction
 * that moves one register to another?
 */
u_int8_t is_instruction_pure_copy(instruction_t* instruction){
	switch(instruction->instruction_type){
		//These are our four candidates
		case MOVB:
		case MOVL:
		case MOVW:
		case MOVQ:
		//Movsd and movss are true copy operations for floating point values
		case MOVSD:
		case MOVSS:
			//If there's a source register we're good
			if(instruction->operands.x86.source_register1 != NULL
				&& instruction->memory_access_type == NO_MEMORY_ACCESS){
				return TRUE;
			}

			//Otherwise we're assigning a constant so this isn't a pure copy
			return FALSE;

		//By default this isn't
		default:
			return FALSE;
	}
}


/**
 * Is this a pure constant assignment instruction?
 */
u_int8_t is_instruction_constant_assignment(instruction_t* instruction){
	switch(instruction->instruction_type){
		//These are our four candidates
		case MOVB:
		case MOVL:
		case MOVW:
		case MOVQ:
			//Not a pure constant assignment
			if(instruction->memory_access_type != NO_MEMORY_ACCESS){
				return FALSE;
			}

			//If this is NULL, it also doesn't count
			if(instruction->operands.x86.source_immediate == NULL){
				return FALSE;
			}

			//Otherwise if we survive to here, we're good
			return TRUE;

		//By default this isn't
		default:
			return FALSE;
	}
}


/**
 * Dynamically allocate and create a temp var
 *
 * Temp Vars do NOT have their lightstack initialized. If ever you are using the stack of a temp
 * var, you are doing something seriously incorrect
*/
three_addr_var_t* emit_temp_var(generic_type_t* type){
	//Let's first create the temporary variable
	three_addr_var_t* var = calloc(1, sizeof(three_addr_var_t)); 

	//Mark this as temporary
	var->variable_type = VARIABLE_TYPE_TEMP;
	//Store the type info
	var->type = type;
	//Store the temp var number
	var->variable_id = get_next_variable_id();

	//Select the size of this variable
	var->variable_size = get_type_size(type);

	//Finally we'll bail out
	return var;
}


/**
 * Emit a local constant temp var
 */
three_addr_var_t* emit_local_constant_temp_var(local_constant_t* local_constant){
	//Let's first create the temporary variable
	three_addr_var_t* var = calloc(1, sizeof(three_addr_var_t)); 

	//This is a special kind of variable that is a local constant variable
	var->variable_type = VARIABLE_TYPE_LOCAL_CONSTANT;

	//Store the local constant inside of the memory region slot
	var->associated_memory_region.local_constant = local_constant;

	//We've used this more than one time
	(local_constant->reference_count)++;

	//Store the type
	var->type = local_constant->type;

	//The size is going to be the size of an address(8 bytes)
	var->variable_size = QUAD_WORD;

	//And give it back
	return var;
}


/**
 * Emit a function pointer temp var
 */
three_addr_var_t* emit_function_pointer_temp_var(symtab_function_record_t* function_record){
	//Let's first create the temporary variable
	three_addr_var_t* var = calloc(1, sizeof(three_addr_var_t)); 

	//This is a special kind of variable that is a local constant variable
	var->variable_type = VARIABLE_TYPE_FUNCTION_ADDRESS;

	//Give this a unique identifier for cloning
	var->variable_id = get_next_variable_id();

	//Store the local constant inside of the memory region slot
	var->associated_memory_region.rip_relative_function = function_record;

	//The type is the signature
	var->type = function_record->signature;

	//The size is going to be the size of an address(8 bytes)
	var->variable_size = QUAD_WORD;

	//And give it back
	return var;
}


/**
 * Create and return a three address initializer of a given type
 */
three_addr_initializer_t* emit_initializer(generic_type_t* type_initializing, initializer_type_t initializer_type){
	//Dynamically allocate it
	three_addr_initializer_t* initializer = calloc(1, sizeof(three_addr_initializer_t));

	//Store the given type and initializer type
	initializer->type = type_initializing;
	initializer->initializer_type = initializer_type;

	/**
	 * IMPORTANT - this needs to have its own unique variable ID that will
	 * never clash with any actual variable, so we use the variable ID system
	 */
	initializer->variable_id = get_next_variable_id();

	//Now let's allocate the initializer list itself
	initializer->results.results_max_index = DEFAULT_INITIALIZER_LIST_SIZE;
	initializer->results.result_array = calloc(sizeof(initializer_result_t), DEFAULT_INITIALIZER_LIST_SIZE);

	//Give back the pointer
	return initializer;
}


/**
 * Dynamically allocate and create a non-temp var. We emit a separate, distinct variable for 
 * each SSA generation. For instance, if we emit x1 and x2, they are distinct. The only thing 
 * that they share is the overall variable that they're linked back to, which stores their type information,
 * etc.
*/
three_addr_var_t* emit_var(symtab_variable_record_t* var){
	//Let's first create the non-temp variable
	three_addr_var_t* emitted_var = calloc(1, sizeof(three_addr_var_t));

	/**
	 * If we have an aliased variable(almost exclusively function
	 * parameters), we will instead emit the alias of that variable instead
	 * of the variable itself
	 */
	if(var->alias != NULL){
		var = var->alias;
	}

	/**
	 * When we emit variables, we want variables that share the
	 * same symtab variable to have the same ID. So, if we notice
	 * that this variable has been set before, we will set the
	 * three_addr_var_t's id to be what this variable has. Otherwise
	 * this is the first time we're doing this and we will generate
	 * a new one
	 */
	if(var->associated_three_addr_var_ids.variable_id == NEVER_SET){
		var->associated_three_addr_var_ids.variable_id = get_next_variable_id();
	}

	//Set this to match the symtab variable
	emitted_var->variable_id = var->associated_three_addr_var_ids.variable_id;
	
	//This is not temporary
	emitted_var->variable_type = VARIABLE_TYPE_NON_TEMP;
	//We always store the type as the type with which this variable was defined in the CFG
	emitted_var->type = var->type_defined_as;
	//And store the symtab record
	emitted_var->linked_var = var;

	//Store the associate stack region(this is usually null)
	emitted_var->associated_memory_region.stack_region = var->stack_region;

	//The membership is also copied
	emitted_var->membership = var->membership;

	//Copy these over
	emitted_var->class_relative_parameter_order = var->class_relative_function_parameter_order;

	//Select the size of this variable
	emitted_var->variable_size = get_type_size(emitted_var->type);

	//And we're all done
	return emitted_var;
}


/**
 * Dynamically allocate and create a non-temp var. We emit a separate, distinct variable for 
 * each SSA generation. For instance, if we emit x1 and x2, they are distinct. The only thing 
 * that they share is the overall variable that they're linked back to, which stores their type information,
 * etc.
 */
three_addr_var_t* emit_var_with_given_type(symtab_variable_record_t* var, generic_type_t* inferred_type){
	//Let's first create the non-temp variable
	three_addr_var_t* emitted_var = calloc(1, sizeof(three_addr_var_t));

	/**
	 * If we have an aliased variable(almost exclusively function
	 * parameters), we will instead emit the alias of that variable instead
	 * of the variable itself
	 */
	if(var->alias != NULL){
		var = var->alias;
	}

	/**
	 * When we emit variables, we want variables that share the
	 * same symtab variable to have the same ID. So, if we notice
	 * that this variable has been set before, we will set the
	 * three_addr_var_t's id to be what this variable has. Otherwise
	 * this is the first time we're doing this and we will generate
	 * a new one
	 */
	if(var->associated_three_addr_var_ids.variable_id == NEVER_SET){
		var->associated_three_addr_var_ids.variable_id = get_next_variable_id();
	}

	//Set this to match the symtab variable
	emitted_var->variable_id = var->associated_three_addr_var_ids.variable_id;

	/**
	 * In this case we are using the type provided to us, not the literal type
	 * of the underlying symtab variable
	 */
	emitted_var->type = inferred_type;
	
	//This is not temporary
	emitted_var->variable_type = VARIABLE_TYPE_NON_TEMP;
	//And store the symtab record
	emitted_var->linked_var = var;

	//Store the associate stack region(this is usually null)
	emitted_var->associated_memory_region.stack_region = var->stack_region;

	//The membership is also copied
	emitted_var->membership = var->membership;

	//Copy these over
	emitted_var->class_relative_parameter_order = var->class_relative_function_parameter_order;

	//Select the size of this variable
	emitted_var->variable_size = get_type_size(emitted_var->type);

	//And we're all done
	return emitted_var;
}


/**
 * Dynamically allocate and create a non-temp var. We emit a separate, distinct variable for 
 * each SSA generation. For instance, if we emit x1 and x2, they are distinct. The only thing 
 * that they share is the overall variable that they're linked back to, which stores their type information,
 * etc.
 *
 * This version of emit var specifically will never use the "alias" field. It's designed specifically
 * for special cases in function inlining and is *not* meant for general use
 */
three_addr_var_t* emit_var_no_alias(symtab_variable_record_t* var){
	//Let's first create the non-temp variable
	three_addr_var_t* emitted_var = calloc(1, sizeof(three_addr_var_t));

	//This is not temporary
	emitted_var->variable_type = VARIABLE_TYPE_NON_TEMP;
	//We always store the type as the type with which this variable was defined in the CFG
	emitted_var->type = var->type_defined_as;
	//And store the symtab record
	emitted_var->linked_var = var;

	//Store the associate stack region(this is usually null)
	emitted_var->associated_memory_region.stack_region = var->stack_region;

	/**
	 * When we emit variables, we want variables that share the
	 * same symtab variable to have the same ID. So, if we notice
	 * that this variable has been set before, we will set the
	 * three_addr_var_t's id to be what this variable has. Otherwise
	 * this is the first time we're doing this and we will generate
	 * a new one
	 */
	if(var->associated_three_addr_var_ids.variable_id == NEVER_SET){
		var->associated_three_addr_var_ids.variable_id = get_next_variable_id();
	}

	//Set this to match the symtab variable
	emitted_var->variable_id = var->associated_three_addr_var_ids.variable_id;

	//The membership is also copied
	emitted_var->membership = var->membership;

	//Copy these over
	emitted_var->class_relative_parameter_order = var->class_relative_function_parameter_order;

	//Select the size of this variable
	emitted_var->variable_size = get_type_size(emitted_var->type);

	//And we're all done
	return emitted_var;
}


/**
 * Create and return a three address var from an existing variable. These special
 * "memory address vars" will represent the memory address of the variable in question
*/
three_addr_var_t* emit_memory_address_var(symtab_variable_record_t* var){
	//Let's first create the non-temp variable
	three_addr_var_t* emitted_var = calloc(1, sizeof(three_addr_var_t));

	/**
	 * If we have an aliased variable(almost exclusively function
	 * parameters), we will instead emit the alias of that variable instead
	 * of the variable itself
	 */
	if(var->alias != NULL){
		var = var->alias;
	}

	/**
	 * When we emit variables, we want variables that share the
	 * same symtab variable to have the same ID. So, if we notice
	 * that this variable has been set before, we will set the
	 * three_addr_var_t's id to be what this variable has. Otherwise
	 * this is the first time we're doing this and we will generate
	 * a new one
	 */
	if(var->associated_three_addr_var_ids.memory_address_variable_id == NEVER_SET){
		var->associated_three_addr_var_ids.memory_address_variable_id = get_next_variable_id();
	}

	//Set this to match the symtab variable exactly
	emitted_var->variable_id = var->associated_three_addr_var_ids.memory_address_variable_id;

	/**
	 * We will need to consider things differently whether or not this variable
	 * is passed via a parameter stack or not. If it is, then we need to 
	 * flag this as a special kind of variable
	 */
	if(var->membership != STACK_PASSED_FUNCTION_PARAMETER){
		//This is a memory address variable. We will flag this for special printing
		emitted_var->variable_type = VARIABLE_TYPE_MEMORY_ADDRESS;

	} else {
		//Flag that this is not a regular memory address - it is a stack memory address
		emitted_var->variable_type = VARIABLE_TYPE_STACK_PARAM_MEMORY_ADDRESS;
	}

	//We always store the type as the type with which this variable was defined in the CFG
	emitted_var->type = var->type_defined_as;
	//And store the symtab record
	emitted_var->linked_var = var;

	//Store the associate stack region(this is usually null)
	emitted_var->associated_memory_region.stack_region = var->stack_region;

	//The membership is also copied
	emitted_var->membership = var->membership;

	//Copy these over
	emitted_var->class_relative_parameter_order= var->class_relative_function_parameter_order;

	//Select the size of this variable
	emitted_var->variable_size = get_type_size(emitted_var->type);

	//And we're all done
	return emitted_var;
}


/**
 * Create and return a three address var from an existing variable. These special
 * "memory address vars" will represent the memory address of the variable in question
*/
three_addr_var_t* emit_memory_address_temp_var(generic_type_t* type, stack_region_t* region){
	//Let's first create the non-temp variable
	three_addr_var_t* emitted_var = calloc(1, sizeof(three_addr_var_t));

	//This is a memory address variable. We will flag this for special printing
	emitted_var->variable_type = VARIABLE_TYPE_MEMORY_ADDRESS;

	//We always store the type as the type with which this variable was defined in the CFG
	emitted_var->type = type;

	//Give it a temp var number
	emitted_var->variable_id = get_next_variable_id();

	//Store the associate stack region(this is usually null)
	emitted_var->associated_memory_region.stack_region = region;

	//Select the size of this variable
	emitted_var->variable_size = get_type_size(emitted_var->type);

	//And we're all done
	return emitted_var;
}


/**
 * Create and return a three address variable that represents the memory address of a stack passed
 * parameter. This is specifically used for copy assignment with pass by copy parameters like structs
 * and unions
 */
three_addr_var_t* emit_stack_param_memory_address_temp_var(generic_type_t* type, stack_region_t* region){
	//Let's first create the non-temp variable
	three_addr_var_t* emitted_var = calloc(1, sizeof(three_addr_var_t));

	//This is a memory address variable. We will flag this for special printing
	emitted_var->variable_type = VARIABLE_TYPE_STACK_PARAM_MEMORY_ADDRESS;

	//We always store the type as the type with which this variable was defined in the CFG
	emitted_var->type = type;

	//Give it a temp var number
	emitted_var->variable_id = get_next_variable_id();

	//Store the associate stack region(this is usually null)
	emitted_var->associated_memory_region.stack_region = region;

	//Select the size of this variable
	emitted_var->variable_size = get_type_size(emitted_var->type);

	//And we're all done
	return emitted_var;
}


/**
 * Create and return a temporary variable from a live range
*/
three_addr_var_t* emit_temp_var_from_live_range(live_range_t* range){
	//Let's first create the non-temp variable
	three_addr_var_t* emitted_var = calloc(1, sizeof(three_addr_var_t));

	//This is a temp var
	emitted_var->variable_type = VARIABLE_TYPE_TEMP;

	//Link this in with our live range
	emitted_var->associated_live_range = range;
	dynamic_array_add(&(range->variables), emitted_var);

	//These are always quad words
	emitted_var->variable_size = QUAD_WORD;

	//And we're all done
	return emitted_var;
}


/**
 * Emit a copy of this variable
 */
three_addr_var_t* emit_var_copy(three_addr_var_t* var){
	//Let's first create the non-temp variable
	three_addr_var_t* emitted_var = calloc(1, sizeof(three_addr_var_t));

	//Copy the memory
	memcpy(emitted_var, var, sizeof(three_addr_var_t));
	
	//Transfer this status over
	emitted_var->variable_type = var->variable_type;

	//Copy the generation level
	emitted_var->ssa_generation = var->ssa_generation;

	return emitted_var;
}


/**
 * Emit a constant that is copied from another constant
 */
three_addr_const_t* emit_constant_copy(three_addr_const_t* constant){
	//Clone the constant
	three_addr_const_t* emitted_const = calloc(1, sizeof(three_addr_const_t));

	//Direct copy over
	memcpy(emitted_const, constant, sizeof(three_addr_const_t));

	return emitted_const;
}


/**
 * Emit a push instruction. We only have one kind of pushing - quadwords - we don't
 * deal with getting granular when pushing
 */
instruction_t* emit_push_instruction(three_addr_var_t* pushee, u_int32_t line_number){
	//First we'll allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//Now we set the type
	instruction->instruction_type = PUSH;

	//We only ever have a source
	instruction->operands.x86.source_register1 = pushee;

	//Finally give it back
	instruction->line_number = line_number;
	return instruction;
}


/**
 * Sometimes we just want to push a given register. We're able to do this
 * by directly emitting a push instruction with the register in it. This
 * saves us allocation overhead
 *
 * This rule is exclusively for general purpose registers
 */
instruction_t* emit_direct_gp_register_push_instruction(general_purpose_register_t reg){
	//First allocate
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//Set the type
	instruction->instruction_type = PUSH_DIRECT_GP;

	//Now we'll set the register
	instruction->push_or_pop_reg.gen_purpose = reg;

	//Now give it back
	return instruction;
}


/**
 * Sometimes we just want to pop a given register. We're able to do this
 * by directly emitting a pop instruction with the register in it. This
 * saves us allocation overhead
 *
 * This rule is exclusively for general purpose registers
 */
instruction_t* emit_direct_gp_register_pop_instruction(general_purpose_register_t reg){
	//First allocate
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//Set the type
	instruction->instruction_type = POP_DIRECT_GP;

	//Now we'll set the register
	instruction->push_or_pop_reg.gen_purpose = reg;

	//Now give it back
	return instruction;
}


/**
 * Emit a PXOR instruction that's already been instruction selected. This is intended to
 * be used by the instruction selector when we need to insert pxor functions for clearing
 * SSE registers
 */
instruction_t* emit_pxor_instruction(three_addr_var_t* destination, three_addr_var_t* source, u_int32_t line_number){
	//First allocate
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//Set the type
	instruction->instruction_type = PXOR;

	//The source and destination are the exact same
	instruction->operands.x86.destination_register = destination;
	instruction->operands.x86.source_register1 = source;

	//Now give it back
	instruction->line_number = line_number;
	return instruction;
}


/**
 * Emit a CLEAR instruction that is meant for the FP register to be zeroed out
 * This function only takes an assignee because that's all that we're clearing
 */
instruction_t* emit_clear_instruction(three_addr_var_t* assignee, u_int32_t line_number){
	//First allocate
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//This is a clear instruction
	instruction->statement_type = THREE_ADDR_CODE_CLEAR_STMT;

	//We've only got an assignee
	instruction->operands.oir.assignee = assignee;

	//And give it back
	instruction->line_number = line_number;
	return instruction;
}


/**
 * Emit a pop instruction. We only have one kind of popping - quadwords - we don't
 * deal with getting granular when popping 
 */
instruction_t* emit_pop_instruction(three_addr_var_t* popee, u_int32_t line_number){
	//First we'll allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//Now we set the type
	instruction->instruction_type = POP;

	//We only ever have a source
	instruction->operands.x86.source_register1 = popee;

	instruction->line_number = line_number;

	//Finally give it back
	return instruction;
}


/**
 * Emit a lea statement that has one operand and an offset
 *
 * This would look something like lea 3(t5), t7
 */
instruction_t* emit_lea_offset_only(three_addr_var_t* assignee, three_addr_var_t* address_operand1, three_addr_const_t* address_offset, u_int32_t line_number){
	//First we allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Now we'll make our populations
	stmt->statement_type = THREE_ADDR_CODE_LEA_STMT;
	stmt->operands.oir.assignee = assignee;

	//Package up and store the addressing operands
	stmt->operands.oir.source_address_expression = (addressing_operands_t){address_operand1, NULL, address_offset, 0, NULL, ADDRESSING_MODE_OFFSET_ONLY};

	//And now we give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a lea statement with no type size multiplier on it
 *
 * This is designed to emit things like lea (t2, t3), t5
 */
instruction_t* emit_lea_operands_only(three_addr_var_t* assignee, three_addr_var_t* address_operand1, three_addr_var_t* address_operand2, u_int32_t line_number){
	//First we allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Now we'll make our populations
	stmt->statement_type = THREE_ADDR_CODE_LEA_STMT;
	stmt->operands.oir.assignee = assignee;

	//Package up and store the addressing operands
	stmt->operands.oir.source_address_expression = (addressing_operands_t){address_operand1, address_operand2, NULL, 0, NULL, ADDRESSING_MODE_REGISTERS_ONLY};

	//And now we give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a lea statement that has operands and an offset
 */
instruction_t* emit_lea_operands_and_offset(three_addr_var_t* assignee, three_addr_var_t* address_operand1, three_addr_var_t* address_operand2, three_addr_const_t* offset, u_int32_t line_number){
	//First we allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Now we'll make our populations
	stmt->statement_type = THREE_ADDR_CODE_LEA_STMT;
	stmt->operands.oir.assignee = assignee;

	//Package up and store the addressing operands
	stmt->operands.oir.source_address_expression = (addressing_operands_t){address_operand1, address_operand2, offset, 0, NULL, ADDRESSING_MODE_REGISTERS_AND_OFFSET};

	//And now we give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a lea statement that has the index, offset, and scale. This corresponds
 * to an addressing mode of ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE
 */
instruction_t* emit_lea_index_offset_and_scale(three_addr_var_t* assignee, three_addr_var_t* address_operand2, three_addr_const_t* offset, u_int64_t scale, u_int32_t line_number){
	//First we allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Now we'll make our populations
	stmt->statement_type = THREE_ADDR_CODE_LEA_STMT;
	stmt->operands.oir.assignee = assignee;

	//Package up and store the addressing operands
	stmt->operands.oir.source_address_expression = (addressing_operands_t){NULL, address_operand2, offset, scale, NULL, ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE};

	//And now we give it back
	stmt->line_number = line_number;
	return stmt;

}


/**
 * Emit a statement that is in LEA form
 */
instruction_t* emit_lea_multiplier_and_operands(three_addr_var_t* assignee, three_addr_var_t* address_operand1, three_addr_var_t* address_operand2, u_int64_t type_size, u_int32_t line_number){
	//First we allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Now we'll make our populations
	stmt->statement_type = THREE_ADDR_CODE_LEA_STMT;
	stmt->operands.oir.assignee = assignee;

	//Package up and store the addressing operands
	stmt->operands.oir.source_address_expression = (addressing_operands_t){address_operand1, address_operand2, NULL, type_size, NULL, ADDRESSING_MODE_REGISTERS_AND_SCALE};

	//And now we give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a lea statement that is used for string calculation(rip relative)
 */
instruction_t* emit_lea_rip_relative_constant(three_addr_var_t* assignee, three_addr_var_t* local_constant, three_addr_var_t* instruction_pointer, u_int32_t line_number){
	//First we allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Now we'll make our populations
	stmt->statement_type = THREE_ADDR_CODE_LEA_STMT;
	stmt->operands.oir.assignee = assignee;

	//Package up and store the addressing operands
	stmt->operands.oir.source_address_expression = (addressing_operands_t){instruction_pointer, NULL, NULL, 0, local_constant, ADDRESSING_MODE_RIP_RELATIVE};

	//And now we give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a lea with the index and scale only
 */
instruction_t* emit_lea_index_and_scale_only(three_addr_var_t* assignee, three_addr_var_t* index, u_int64_t scale, u_int32_t line_number){
	//First we allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Now we'll make our populations
	stmt->statement_type = THREE_ADDR_CODE_LEA_STMT;
	stmt->operands.oir.assignee = assignee;

	//Package up and store the addressing operands
	stmt->operands.oir.source_address_expression = (addressing_operands_t){NULL, index, NULL, scale, NULL, ADDRESSING_MODE_INDEX_AND_SCALE};

	//And now we give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Directly emit an idle statement
 */
instruction_t* emit_idle_instruction(u_int32_t line_number){
	//First we allocate
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Store the class
	stmt->statement_type = THREE_ADDR_CODE_IDLE_STMT;

	//And we're done
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Print an 8-bit register out. The names used for these are still
 * 64 bits because 8, 16, 32 and 64 bit uses can't occupy the same register at the 
 * same time
 */
static void print_8_bit_register_name(FILE* fl, general_purpose_register_t reg){
	//One large switch based on what it is
	switch (reg) {
		case NO_REG_GEN_PURPOSE:
			fprintf(fl, "NOREG8");
			break;
		case RAX:
			fprintf(fl, "%%al");
			break;
		case RBX:
			fprintf(fl, "%%bl");
			break;
		case RCX:
			fprintf(fl, "%%cl");
			break;
		case RDX:
			fprintf(fl, "%%dl");
			break;
		case RSI:
			fprintf(fl, "%%sil");
			break;
		case RDI:
			fprintf(fl, "%%dil");
			break;
		case RBP:
			fprintf(fl, "%%bpl");
			break;
		case RSP:
			fprintf(fl, "%%spl");
			break;
		//This one should never happen
		case RIP:
			printf("ERROR");
			break;
		case R8:
			fprintf(fl, "%%r8b");
			break;
		case R9:
			fprintf(fl, "%%r9b");
			break;
		case R10:
			fprintf(fl, "%%r10b");
			break;
		case R11:
			fprintf(fl, "%%r11b");
			break;
		case R12:
			fprintf(fl, "%%r12b");
			break;
		case R13:
			fprintf(fl, "%%r13b");
			break;
		case R14:
			fprintf(fl, "%%r14b");
			break;
		case R15:
			fprintf(fl, "%%r15b");
			break;
	}
}



/**
 * Print a 16-bit register out. The names used for these are still
 * 64 bits because 32 and 64 bit uses can't occupy the same register at the 
 * same time
 */
static void print_16_bit_register_name(FILE* fl, general_purpose_register_t reg){
	//One large switch based on what it is
	switch (reg) {
		case NO_REG_GEN_PURPOSE:
			fprintf(fl, "NOREG16");
			break;
		case RAX:
			fprintf(fl, "%%ax");
			break;
		case RBX:
			fprintf(fl, "%%bx");
			break;
		case RCX:
			fprintf(fl, "%%cx");
			break;
		case RDX:
			fprintf(fl, "%%dx");
			break;
		case RSI:
			fprintf(fl, "%%si");
			break;
		case RDI:
			fprintf(fl, "%%di");
			break;
		case RBP:
			fprintf(fl, "%%bp");
			break;
		case RSP:
			fprintf(fl, "%%sp");
			break;
		//This one should never happen
		case RIP:
			printf("ERROR");
			break;
		case R8:
			fprintf(fl, "%%r8w");
			break;
		case R9:
			fprintf(fl, "%%r9w");
			break;
		case R10:
			fprintf(fl, "%%r10w");
			break;
		case R11:
			fprintf(fl, "%%r11w");
			break;
		case R12:
			fprintf(fl, "%%r12w");
			break;
		case R13:
			fprintf(fl, "%%r13w");
			break;
		case R14:
			fprintf(fl, "%%r14w");
			break;
		case R15:
			fprintf(fl, "%%r15w");
			break;
	}
}


/**
 * Print a 32-bit register out. The names used for these are still
 * 64 bits because 32 and 64 bit uses can't occupy the same register at the 
 * same time
 */
static void print_32_bit_register_name(FILE* fl, general_purpose_register_t reg){
	//One large switch based on what it is
	switch (reg) {
		case NO_REG_GEN_PURPOSE:
			fprintf(fl, "NOREG32");
			break;
		case RAX:
			fprintf(fl, "%%eax");
			break;
		case RBX:
			fprintf(fl, "%%ebx");
			break;
		case RCX:
			fprintf(fl, "%%ecx");
			break;
		case RDX:
			fprintf(fl, "%%edx");
			break;
		case RSI:
			fprintf(fl, "%%esi");
			break;
		case RDI:
			fprintf(fl, "%%edi");
			break;
		case RBP:
			fprintf(fl, "%%ebp");
			break;
		case RSP:
			fprintf(fl, "%%esp");
			break;
		//This one should never happen
		case RIP:
			printf("ERROR");
			break;
		case R8:
			fprintf(fl, "%%r8d");
			break;
		case R9:
			fprintf(fl, "%%r9d");
			break;
		case R10:
			fprintf(fl, "%%r10d");
			break;
		case R11:
			fprintf(fl, "%%r11d");
			break;
		case R12:
			fprintf(fl, "%%r12d");
			break;
		case R13:
			fprintf(fl, "%%r13d");
			break;
		case R14:
			fprintf(fl, "%%r14d");
			break;
		case R15:
			fprintf(fl, "%%r15d");
			break;
	}
}


/**
 * Print a 64 bit register name out
 */
static void print_64_bit_register_name(FILE* fl, general_purpose_register_t reg){
	//One large switch based on what it is
	switch (reg) {
		case NO_REG_GEN_PURPOSE:
			fprintf(fl, "NOREG64");
			break;
		case RAX:
			fprintf(fl, "%%rax");
			break;
		case RBX:
			fprintf(fl, "%%rbx");
			break;
		case RCX:
			fprintf(fl, "%%rcx");
			break;
		case RDX:
			fprintf(fl, "%%rdx");
			break;
		case RSI:
			fprintf(fl, "%%rsi");
			break;
		case RDI:
			fprintf(fl, "%%rdi");
			break;
		case RBP:
			fprintf(fl, "%%rbp");
			break;
		case RSP:
			fprintf(fl, "%%rsp");
			break;
		case RIP:
			fprintf(fl, "%%rip");
			break;
		case R8:
			fprintf(fl, "%%r8");
			break;
		case R9:
			fprintf(fl, "%%r9");
			break;
		case R10:
			fprintf(fl, "%%r10");
			break;
		case R11:
			fprintf(fl, "%%r11");
			break;
		case R12:
			fprintf(fl, "%%r12");
			break;
		case R13:
			fprintf(fl, "%%r13");
			break;
		case R14:
			fprintf(fl, "%%r14");
			break;
		case R15:
			fprintf(fl, "%%r15");
			break;
	}
}


/**
 * Print a single precision SSE register out
 */
void print_single_precision_sse_register(FILE* fl, sse_register_t reg){
	switch(reg){
		//Exclusively for debug purposes. Under normal operation, we shouldn't be hitting this
		case NO_REG_SSE:
			fprintf(fl, "NOREG Single Precision");
			break;
		case XMM0:
			fprintf(fl, "%%xmm0");
			break;
		case XMM1:
			fprintf(fl, "%%xmm1");
			break;
		case XMM2:
			fprintf(fl, "%%xmm2");
			break;
		case XMM3:
			fprintf(fl, "%%xmm3");
			break;
		case XMM4:
			fprintf(fl, "%%xmm4");
			break;
		case XMM5:
			fprintf(fl, "%%xmm5");
			break;
		case XMM6:
			fprintf(fl, "%%xmm6");
			break;
		case XMM7:
			fprintf(fl, "%%xmm7");
			break;
		case XMM8:
			fprintf(fl, "%%xmm8");
			break;
		case XMM9:
			fprintf(fl, "%%xmm9");
			break;
		case XMM10:
			fprintf(fl, "%%xmm10");
			break;
		case XMM11:
			fprintf(fl, "%%xmm11");
			break;
		case XMM12:
			fprintf(fl, "%%xmm12");
			break;
		case XMM13:
			fprintf(fl, "%%xmm13");
			break;
		case XMM14:
			fprintf(fl, "%%xmm14");
			break;
		case XMM15:
			fprintf(fl, "%%xmm15");
			break;
	}
}


/**
 * Print a double precision SSE register out
 */
void print_double_precision_sse_register(FILE* fl, sse_register_t reg){
	switch(reg){
		//Exclusively for debug purposes. Under normal operation, we shouldn't be hitting this
		case NO_REG_SSE:
			fprintf(fl, "NOREG Doulbe Precision");
			break;
		case XMM0:
			fprintf(fl, "%%xmm0");
			break;
		case XMM1:
			fprintf(fl, "%%xmm1");
			break;
		case XMM2:
			fprintf(fl, "%%xmm2");
			break;
		case XMM3:
			fprintf(fl, "%%xmm3");
			break;
		case XMM4:
			fprintf(fl, "%%xmm4");
			break;
		case XMM5:
			fprintf(fl, "%%xmm5");
			break;
		case XMM6:
			fprintf(fl, "%%xmm6");
			break;
		case XMM7:
			fprintf(fl, "%%xmm7");
			break;
		case XMM8:
			fprintf(fl, "%%xmm8");
			break;
		case XMM9:
			fprintf(fl, "%%xmm9");
			break;
		case XMM10:
			fprintf(fl, "%%xmm10");
			break;
		case XMM11:
			fprintf(fl, "%%xmm11");
			break;
		case XMM12:
			fprintf(fl, "%%xmm12");
			break;
		case XMM13:
			fprintf(fl, "%%xmm13");
			break;
		case XMM14:
			fprintf(fl, "%%xmm14");
			break;
		case XMM15:
			fprintf(fl, "%%xmm15");
			break;
	}
}


/**
 * Print a double quad word SSE register out
 */
void print_double_quad_word_sse_register(FILE* fl, sse_register_t reg){
	switch(reg){
		//Exclusively for debug purposes. Under normal operation, we shouldn't be hitting this
		case NO_REG_SSE:
			fprintf(fl, "NOREG Double Quad Word");
			break;
		case XMM0:
			fprintf(fl, "%%xmm0");
			break;
		case XMM1:
			fprintf(fl, "%%xmm1");
			break;
		case XMM2:
			fprintf(fl, "%%xmm2");
			break;
		case XMM3:
			fprintf(fl, "%%xmm3");
			break;
		case XMM4:
			fprintf(fl, "%%xmm4");
			break;
		case XMM5:
			fprintf(fl, "%%xmm5");
			break;
		case XMM6:
			fprintf(fl, "%%xmm6");
			break;
		case XMM7:
			fprintf(fl, "%%xmm7");
			break;
		case XMM8:
			fprintf(fl, "%%xmm8");
			break;
		case XMM9:
			fprintf(fl, "%%xmm9");
			break;
		case XMM10:
			fprintf(fl, "%%xmm10");
			break;
		case XMM11:
			fprintf(fl, "%%xmm11");
			break;
		case XMM12:
			fprintf(fl, "%%xmm12");
			break;
		case XMM13:
			fprintf(fl, "%%xmm13");
			break;
		case XMM14:
			fprintf(fl, "%%xmm14");
			break;
		case XMM15:
			fprintf(fl, "%%xmm15");
			break;
	}
}


/**
 * Print a variable in name only. There are no spaces around the variable, and there
 * will be no newline inserted at all. This is meant solely for the use of the "print_three_addr_code_stmt"
 * and nothing more. This function is also designed to take into account the indirection aspected as well
 */
void print_variable(FILE* fl, three_addr_var_t* variable, variable_printing_mode_t mode){
	//Go based on what printing mode we're after
	switch(mode){
		case PRINTING_LIVE_RANGES:
			//Handle this special case
			if(variable->variable_type == VARIABLE_TYPE_LOCAL_CONSTANT){
				fprintf(fl, ".LC%d", variable->associated_memory_region.local_constant->local_constant_id);
				break;
			}

			fprintf(fl, "LR%d", variable->associated_live_range->live_range_id);
			break;

		case PRINTING_REGISTERS:
			//Handle this special case
			if(variable->variable_type == VARIABLE_TYPE_LOCAL_CONSTANT){
				fprintf(fl, ".LC%d", variable->associated_memory_region.local_constant->local_constant_id);
				break;
			}

			//Once we get to this, we need to based on the live range class. There
			//are 2 different classes - SSE and general purpose
			switch(variable->associated_live_range->live_range_class){
				case LIVE_RANGE_CLASS_GEN_PURPOSE:
					//Special edge case
					if(variable->associated_live_range->reg.gen_purpose == NO_REG_GEN_PURPOSE){
						fprintf(fl, "LR%d", variable->associated_live_range->live_range_id);
						break;
					}
					
					//Switch based on the variable's size to print out the register
					switch(variable->variable_size){
						case QUAD_WORD:
							print_64_bit_register_name(fl, variable->associated_live_range->reg.gen_purpose);
							break;
						case DOUBLE_WORD:
							print_32_bit_register_name(fl, variable->associated_live_range->reg.gen_purpose);
							break;
						case WORD:
							print_16_bit_register_name(fl, variable->associated_live_range->reg.gen_purpose);
							break;
						case BYTE:
							print_8_bit_register_name(fl, variable->associated_live_range->reg.gen_purpose);
							break;
						default:
							printf("Fatal internal compiler error: unknown/invalid general purpose variable size encountered\n");
							exit(1);
					}

					break;

				/**
				 * SSE registers can be single/double precision or the special double quad word type
				 */
				case LIVE_RANGE_CLASS_SSE:
					/**
					 * We have 3 
					 */
					switch(variable->variable_size){
						case SINGLE_PRECISION:
							print_single_precision_sse_register(fl, variable->associated_live_range->reg.sse_reg);
							break;
						case DOUBLE_PRECISION:
							print_double_precision_sse_register(fl, variable->associated_live_range->reg.sse_reg);
							break;
						case DOUBLE_QUAD_WORD:
							print_double_quad_word_sse_register(fl, variable->associated_live_range->reg.sse_reg);
							break;
						default:
							printf("Fatal internal compiler error: unknown/invalid SSE variable size encountered\n");
							exit(1);
					}

					break;
			}

			break;

		default:
			//Go based on our type of var here
			switch(variable->variable_type){
				case VARIABLE_TYPE_TEMP:
					//Print out it's temp var number
					fprintf(fl, "t%d", variable->variable_id);
					break;

				case VARIABLE_TYPE_NON_TEMP:
					//Print out the SSA generation along with the variable
					fprintf(fl, "%s_%d", variable->linked_var->var_name.string, variable->ssa_generation);
					break;

				case VARIABLE_TYPE_LOCAL_CONSTANT:
					fprintf(fl, ".LC%d", variable->associated_memory_region.local_constant->local_constant_id);
					break;

				case VARIABLE_TYPE_FUNCTION_ADDRESS:
					fprintf(fl, "%s", variable->associated_memory_region.rip_relative_function->func_name.string);
					break;
					
				case VARIABLE_TYPE_MEMORY_ADDRESS:
					if(variable->linked_var != NULL){
						//Print out the normal version, plus the MEM<> wrapper
						fprintf(fl, "MEM<%s_%d>", variable->linked_var->var_name.string, variable->ssa_generation);
					} else {
						fprintf(fl, "MEM<t%d>", variable->variable_id);
					}

					break;

				case VARIABLE_TYPE_STACK_PARAM_MEMORY_ADDRESS:
					if(variable->linked_var != NULL){
						//Print out the normal version, plus the MEM<> wrapper
						fprintf(fl, "PARAMETER_MEM<%s_%d>", variable->linked_var->var_name.string, variable->ssa_generation);
					} else {
						fprintf(fl, "PARAMETER_MEM<t%d>", variable->variable_id);
					}

					break;
			}

			break;
	}
}


/**
 * Print a constant. This is a helper method to avoid excessive code duplication
 */
static void print_three_addr_constant(FILE* fl, three_addr_const_t* constant){
	switch(constant->const_type){
		case BYTE_CONST:
			fprintf(fl, "%d", constant->constant_value.signed_byte_constant);
			break;

		case BYTE_CONST_FORCE_U:
			fprintf(fl, "%d", constant->constant_value.unsigned_byte_constant);
			break;

		case SHORT_CONST:
			fprintf(fl, "%d", constant->constant_value.signed_short_constant);
			break;

		case SHORT_CONST_FORCE_U:
			fprintf(fl, "%d", constant->constant_value.unsigned_short_constant);
			break;

		case INT_CONST:
			fprintf(fl, "%d", constant->constant_value.signed_integer_constant);
			break;

		case INT_CONST_FORCE_U:
			fprintf(fl, "%d", constant->constant_value.unsigned_integer_constant);
			break;

		case LONG_CONST:
			fprintf(fl, "%ld", constant->constant_value.signed_long_constant);
			break;

		case LONG_CONST_FORCE_U:
			fprintf(fl, "%ld", constant->constant_value.unsigned_long_constant);
			break;

		case FLOAT_CONST:
			fprintf(fl, "%f", constant->constant_value.float_constant);
			break;

		case DOUBLE_CONST:
			fprintf(fl, "%f", constant->constant_value.double_constant);
			break;

		case CHAR_CONST:
			//Special case here to for display reasons
			if(constant->constant_value.char_constant == 0){
				fprintf(fl, "'\\0'");
			} else {
				fprintf(fl, "'%c'", constant->constant_value.char_constant);
			}
			break;

		case STR_CONST:
			fprintf(fl, "\"%s\"", constant->constant_value.string_constant.string);
			break;

		case FUNC_CONST:
			fprintf(fl, "%s", constant->constant_value.function_constant->func_name.string);
			break;

		/**
		 * This special kind of constant value is going to survive until after
		 * we do register allocation. We will print it out symbolically until then
		 */
		case STACK_PASSED_PARAM_OFFSET:
			fprintf(fl, "<Stack Passed Offset Region %d", constant->constant_value.parameter_passed_stack_region->stack_region_id);

			//We're able to have adjustments in here. If we do, print that out too
			if(constant->constant_adjustment != 0){
				fprintf(fl, " adjusted by %ld", constant->constant_adjustment);
			}

			//Now the ending
			fprintf(fl, ">");

			break;

		//To stop compiler warnings
		default:
			printf("Fatal Internal Compiler Error: Attempt to print unrecognized function type");
			exit(1);
	}
}


/**
 * Print the parameter results array to the given buffer
 */
static void print_parameter_results_array(FILE* fl, parameter_results_array_t* array, variable_printing_mode_t printing_mode){
	fprintf(fl, "(");

	for(int32_t i = 0; i < array->current_index; i++){
		parameter_result_t* result = get_result_at_index(array, i);

		switch(result->result_type){
			case PARAM_RESULT_TYPE_VAR: {
				print_variable(fl, result->param_result.variable_result, printing_mode);
				break;
			}

			case PARAM_RESULT_TYPE_CONST: {
				print_three_addr_constant(fl, result->param_result.constant_result);
				break;
			}

			case PARAM_RESULT_TYPE_INITIALIZER: {
				print_initializer(fl, result->param_result.initializer_result, printing_mode);
				break;
			}
		}

		//Comma printing if appropriate
		if(i != array->current_index - 1){
			fprintf(fl, ", ");
		}
	}

	fprintf(fl, ")");
}


/**
 * Print out a generic three address variable parameter array. It is assumed that all entries in the
 * dynamic array are in fact three address variable pointers
 */
static void print_parameter_array(FILE* fl, dynamic_array_t* parameter_array, variable_printing_mode_t printing_mode){
	fprintf(fl, "(");

	for(int32_t i = 0; i < parameter_array->current_index; i++){
		three_addr_var_t* func_param = dynamic_array_get_at(parameter_array, i);
		print_variable(fl, func_param, printing_mode);

		//If we need to, print out a comma
		if(i != parameter_array->current_index - 1){
			fprintf(fl, ", ");
		}
	}

	fprintf(fl, ")");
}


/**
 * Print out a global variable string constant. All that this does is point to the internal
 * constant and print it
 */
static inline void print_global_variable_string_constant(FILE* fl, three_addr_const_t* string_constant){
	fprintf(fl, "\t.string ");
	print_string_constant(fl, string_constant->constant_value.string_constant.string);
	fprintf(fl, "\n");
}


/**
 * Specialized printing based on what kind of constant is printed out
 * in a global variable context
 */
static void print_global_variable_constant(FILE* fl, three_addr_const_t* global_variable_constant){
	//For any float constant printing
	int32_t lower_32_bits;
	int32_t upper_32_bits;

	//Go based on the register type, not anything else. We will always print the signed version
	//because at the end of the day we're just trying to write down the bit values, nothing else
	switch(global_variable_constant->const_type){
		case CHAR_CONST:
			fprintf(fl, "\t.byte %d\n", global_variable_constant->constant_value.char_constant);
			break;
		case BYTE_CONST:
			fprintf(fl, "\t.byte %d\n", global_variable_constant->constant_value.signed_byte_constant);
			break;
		case BYTE_CONST_FORCE_U:
			fprintf(fl, "\t.byte %d\n", global_variable_constant->constant_value.unsigned_byte_constant);
			break;
		case SHORT_CONST:
			fprintf(fl, "\t.value %d\n", global_variable_constant->constant_value.signed_short_constant);
			break;
		case SHORT_CONST_FORCE_U:
			fprintf(fl, "\t.value %d\n", global_variable_constant->constant_value.unsigned_short_constant);
			break;
		case INT_CONST:
			fprintf(fl, "\t.long %d\n", global_variable_constant->constant_value.signed_integer_constant);
			break;
		case INT_CONST_FORCE_U:
			fprintf(fl, "\t.long %d\n", global_variable_constant->constant_value.unsigned_integer_constant);
			break;
		case LONG_CONST:
			fprintf(fl, "\t.quad %ld\n", global_variable_constant->constant_value.signed_long_constant);
			break;
		case LONG_CONST_FORCE_U:
			fprintf(fl, "\t.quad %ld\n", global_variable_constant->constant_value.unsigned_long_constant);
			break;
		case FLOAT_CONST:
			//Cast to an int, then dereference. we want the bytes, not an estimation
			lower_32_bits = *((int32_t*)(&(global_variable_constant->constant_value.float_constant)));
			fprintf(fl,  "\t.long %d\n", lower_32_bits);
			break;
		case DOUBLE_CONST:
			//Grab the lower 32 bits out first
			lower_32_bits = *((int64_t*)(&(global_variable_constant->constant_value.double_constant))) & 0xFFFFFFFF;
			//Then the upper 32
			upper_32_bits = (*((int64_t*)(&(global_variable_constant->constant_value.double_constant))) >> 32) & 0xFFFFFFFF;
			fprintf(fl,  "\t.long %d\n\t.long %d\n", lower_32_bits, upper_32_bits);
			break;
		case STR_CONST:
			print_global_variable_string_constant(fl, global_variable_constant);
			break;
		/**
		 * For a relative address constants, we print a quad word pointer to the local constant
		 */
		case REL_ADDRESS_CONST:
			fprintf(fl, "\t.quad .LC%d\n", global_variable_constant->constant_value.local_constant_address->associated_memory_region.local_constant->local_constant_id); 
			break;

		/**
		 * For padding constants, the field that we are after is stored inside of the constant
		 * adjustment field
		 */
		case PADDING_CONST:
			fprintf(fl, "\t.zero %ld\n", global_variable_constant->constant_adjustment);
			break;

		//Catch-all should anything go wrong
		default:
			printf("Fatal internal compiler error: unrecognized global variable type encountered\n");
			exit(1);
	}
}


/**
 * Print all given global variables who's use count is not 0
 */
void print_all_global_variables(FILE* fl, dynamic_array_t* global_variables){
	//Just bail out if this is the case
	if(global_variables == NULL || global_variables->current_index == 0){
		return;
	}

	//If it's needed later on
	dynamic_array_t initializer_values;

	//Run through all of them
	for(u_int16_t i = 0; i < global_variables->current_index; i++){
		//Grab the variable out
		global_variable_t* variable = dynamic_array_get_at(global_variables, i);

		//Extract the name
		char* name = variable->variable->var_name.string;

		//If this is a public global variable, then we will mark it as such
		if(variable->variable->visibility == VISIBILITY_TYPE_PUBLIC){
			fprintf(fl, "\t.globl %s\n", name);
		}

		//If it's not initialized, it goes to .bss. If it is initialized, it
		//goes to .data
		if(variable->initializer_type == GLOBAL_VAR_INITIALIZER_NONE){
			fprintf(fl, "\t.bss\n");
		//Tell the linker that this is relative writeable data
		} else if(variable->is_relative == TRUE) {
			fprintf(fl, "\t.section .data.rel.local,\"aw\"\n");
		} else {
			fprintf(fl, "\t.data\n");
		}

		//Now print out the alignment
		fprintf(fl, "\t.align %d\n", get_data_section_alignment(variable->variable->type_defined_as));
		
		//Now print out our type, it's always @Object
		fprintf(fl, "\t.type %s, @object\n", name);

		//Now emit the relevant type
		fprintf(fl, "\t.size %s, %d\n", name, variable->variable->type_defined_as->type_size);

		//Now fianlly we'll print the value out
		fprintf(fl, "%s:\n", name);

		//Go based on what kind of initializer we have
		switch(variable->initializer_type){
			//If we have no initializer, we make everything go to zero
			case GLOBAL_VAR_INITIALIZER_NONE:
				fprintf(fl, "\t.zero %d\n", variable->variable->type_defined_as->type_size);
				break;
				
			//For a constant, we print the value out as a .long
			case GLOBAL_VAR_INITIALIZER_CONSTANT:
				//We'll add some special handling here - some constants take special treatment
				print_global_variable_constant(fl, variable->initializer_value.constant_value);
				break;

			//Handle a global var string constant
			case GLOBAL_VAR_INITIALIZER_STRING:
				print_global_variable_string_constant(fl, variable->initializer_value.constant_value);
				break;

			//For an array, we loop through and print them all as constants in order
			case GLOBAL_VAR_INITIALIZER_ARRAY:
				//Extract this
				initializer_values = variable->initializer_value.array_initializer_values;

				//Run through all the values
				for(int32_t i = 0; i < initializer_values.current_index; i++){
					//These will always be constant values
					three_addr_const_t* constant_value = dynamic_array_get_at(&initializer_values, i);

					//Emit the constant value here
					print_global_variable_constant(fl, constant_value);
				}

				break;

			//For a struct, we loop through and print them all as constants in order
			case GLOBAL_VAR_INITIALIZER_STRUCT:
				//Extract this
				 initializer_values = variable->initializer_value.struct_initializer_values;

				//Run through all the values
				for(int32_t i = 0; i < initializer_values.current_index; i++){
					//These will always be constant values
					three_addr_const_t* constant_value = dynamic_array_get_at(&initializer_values, i);

					//Emit the constant value here
					print_global_variable_constant(fl, constant_value);
				}

				break;
				
			default:
				printf("Fatal internal compiler error: Unrecognized global variable initializer type\n");
				exit(1);
		}
	}
}


/**
 * Print a live range out
 */
void print_live_range(FILE* fl, live_range_t* live_range){
	fprintf(fl, "LR%d", live_range->live_range_id);
}


/**
 * Print a constant. This is a helper method to avoid excessive code duplication
 */
static void print_three_addr_constant(FILE* fl, three_addr_const_t* constant){
	switch(constant->const_type){
		case BYTE_CONST:
			fprintf(fl, "%d", constant->constant_value.signed_byte_constant);
			break;

		case BYTE_CONST_FORCE_U:
			fprintf(fl, "%d", constant->constant_value.unsigned_byte_constant);
			break;

		case SHORT_CONST:
			fprintf(fl, "%d", constant->constant_value.signed_short_constant);
			break;

		case SHORT_CONST_FORCE_U:
			fprintf(fl, "%d", constant->constant_value.unsigned_short_constant);
			break;

		case INT_CONST:
			fprintf(fl, "%d", constant->constant_value.signed_integer_constant);
			break;

		case INT_CONST_FORCE_U:
			fprintf(fl, "%d", constant->constant_value.unsigned_integer_constant);
			break;

		case LONG_CONST:
			fprintf(fl, "%ld", constant->constant_value.signed_long_constant);
			break;

		case LONG_CONST_FORCE_U:
			fprintf(fl, "%ld", constant->constant_value.unsigned_long_constant);
			break;

		case FLOAT_CONST:
			fprintf(fl, "%f", constant->constant_value.float_constant);
			break;

		case DOUBLE_CONST:
			fprintf(fl, "%f", constant->constant_value.double_constant);
			break;

		case CHAR_CONST:
			//Special case here to for display reasons
			if(constant->constant_value.char_constant == 0){
				fprintf(fl, "'\\0'");
			} else {
				fprintf(fl, "'%c'", constant->constant_value.char_constant);
			}
			break;

		case STR_CONST:
			fprintf(fl, "\"");
			print_string_constant(fl, constant->constant_value.string_constant.string);
			fprintf(fl, "\"");
			break;

		case FUNC_CONST:
			fprintf(fl, "%s", constant->constant_value.function_constant->func_name.string);
			break;

		/**
		 * This special kind of constant value is going to survive until after
		 * we do register allocation. We will print it out symbolically until then
		 */
		case STACK_PASSED_PARAM_OFFSET:
			fprintf(fl, "<Stack Passed Offset Region %d", constant->constant_value.parameter_passed_stack_region->stack_region_id);

			//We're able to have adjustments in here. If we do, print that out too
			if(constant->constant_adjustment != 0){
				fprintf(fl, " adjusted by %ld", constant->constant_adjustment);
			}

			//Now the ending
			fprintf(fl, ">");

			break;

		//To stop compiler warnings
		default:
			printf("Fatal Internal Compiler Error: Attempt to print unrecognized function type");
			exit(1);
	}
}


/**
 * Print a three address initializer. These should only exist during the OIR stage, once these
 * have been converted to assembly they should not exist anymore
 */
void print_initializer(FILE* fl, three_addr_initializer_t* initializer, variable_printing_mode_t mode){
	//Determine if this was an array or struct initializer
	const char* initializer_start_delimiter = initializer->initializer_type == INITIALIZER_TYPE_ARRAY ? "[" : "{";
	const char* initializer_end_delimiter = initializer->initializer_type == INITIALIZER_TYPE_ARRAY ? "]" : "}";

	//Print out the start delimeter
	fprintf(fl, "%s", initializer_start_delimiter);

	//Now run through every single result and print
	for(int32_t i = 0; i < initializer->results.results_current_index; i++){
		//Get the result out
		initializer_result_t* result = get_intializer_result_at_index(initializer, i);

		switch(result->result_type){
			case INITIALIZER_RESULT_TYPE_VARIABLE:
				print_variable(fl, result->value.variable_value, mode);
				break;
			case INITIALIZER_RESULT_TYPE_CONSTANT:
				print_three_addr_constant(fl, result->value.constant_value);
				break;
			case INITIALIZER_RESULT_TYPE_SUB_INITIALIZER:
				print_initializer(fl, result->value.initializer_value, mode);
				break;
		}

		if(i != initializer->results.results_current_index - 1){
			fprintf(fl, ", ");
		}
	}

	//Print out the end delimeter
	fprintf(fl, "%s", initializer_end_delimiter);
}


/**
 * Turn an operand into a string
 */
static char* op_to_string(ollie_token_t op){
	//Whatever we have here
	switch (op) {
		case PLUS:
			return "+";
		case MINUS:
			return "-";
		case STAR:
			return "*";
		case F_SLASH:
			return "/";
		case MOD:
			return "%";
		case G_THAN:
			return ">";
		case L_THAN:
			return "<";
		case L_SHIFT:
			return "<<";
		case R_SHIFT:
			return ">>";
		case SINGLE_AND:
			return "&";
		case SINGLE_OR:
			return "|";
		case CARROT:
			return "^";
		case DOUBLE_OR:
			return "||";
		case DOUBLE_AND:
			return "&&";
		case DOUBLE_EQUALS:
			return "==";
		case NOT_EQUALS:
			return "!=";
		case G_THAN_OR_EQ:
			return ">=";
		case L_THAN_OR_EQ:
			return "<=";
		//Should never happen, but just in case
		default:
			exit(1);
	}
}


/**
 * Convert a jump type to a string
 */
static char* branch_type_to_string(branch_type_t branch_type){
	switch(branch_type){
		case BRANCH_A:
			return "cbranch_a";
		case BRANCH_AE:
			return "cbranch_ae";
		case BRANCH_B:
			return "cbranch_b";
		case BRANCH_BE:
			return "cbranch_be";
		case BRANCH_E:
			return "cbranch_e";
		case BRANCH_NE:
			return "cbranch_ne";
		case BRANCH_Z:
			return "cbranch_z";
		case BRANCH_NZ:
			return "cbranch_nz";
		case BRANCH_GE:
			return "cbranch_ge";
		case BRANCH_G:
			return "cbranch_g";
		case BRANCH_LE:
			return "cbranch_le";
		case BRANCH_L:
			return "cbranch_l";
		//SHould never get here
		default:
			fprintf(stderr, "Fatal internal compiler error: Invalid branch type detected");
			exit(1);
	}
}


/**
 * Print out an OIR addressing mode expression. This is specifically just for OIR instructions, there is a separate
 * version for x86 instructions
 */
static void print_OIR_addressing_mode_expression(FILE* fl, addressing_operands_t* addressing_expression, variable_printing_mode_t mode){
	switch (addressing_expression->addressing_mode) {
		case ADDRESSING_MODE_BASE_ADDRESS_ONLY: {
			fprintf(fl, "(");
			print_variable(fl, addressing_expression->address_operand1, mode);
			fprintf(fl, ")");
			break;
		}

		case ADDRESSING_MODE_RIP_RELATIVE: {
			print_variable(fl, addressing_expression->rip_offset_var, mode);
			fprintf(fl, "(");
			print_variable(fl, addressing_expression->address_operand1, mode);
			fprintf(fl, ")");
		   	break;
		}

		case ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET: {
			print_three_addr_constant(fl, addressing_expression->address_offset);
			fprintf(fl, "+");
			print_variable(fl, addressing_expression->rip_offset_var, mode);
			fprintf(fl, "(");
			print_variable(fl, addressing_expression->address_operand1, mode);
			fprintf(fl, ")");
		   	break;
		}

		case ADDRESSING_MODE_REGISTERS_AND_SCALE: {
			fprintf(fl, "(");
			print_variable(fl, addressing_expression->address_operand1, mode);
			fprintf(fl, ", ");
			print_variable(fl, addressing_expression->address_operand2, mode);
			fprintf(fl, ", ");
			fprintf(fl, "%ld", addressing_expression->address_multiplier);
			fprintf(fl, ")");
			break;
		}

		case ADDRESSING_MODE_OFFSET_ONLY: {
			print_three_addr_constant(fl, addressing_expression->address_offset);
			fprintf(fl, "(");
			print_variable(fl, addressing_expression->address_operand1, mode);
			fprintf(fl, ")");
			break;
		}

		case ADDRESSING_MODE_REGISTERS_ONLY: {
			fprintf(fl, "(");
			print_variable(fl, addressing_expression->address_operand1, mode);
			fprintf(fl, ", ");
			print_variable(fl, addressing_expression->address_operand2, mode);
			fprintf(fl, ")");
			break;
		}

		case ADDRESSING_MODE_REGISTERS_AND_OFFSET: {
			print_three_addr_constant(fl, addressing_expression->address_offset);
			fprintf(fl, "(");
			print_variable(fl, addressing_expression->address_operand1, mode);
			fprintf(fl, ", ");
			print_variable(fl, addressing_expression->address_operand2, mode);
			fprintf(fl, ")");
			break;
		}

		case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE: {
			print_three_addr_constant(fl, addressing_expression->address_offset);
			fprintf(fl, "(");
			print_variable(fl, addressing_expression->address_operand1, mode);
			fprintf(fl, ", ");
			print_variable(fl, addressing_expression->address_operand2, mode);
			fprintf(fl, ", %ld)", addressing_expression->address_multiplier);
			break;
		}

		case ADDRESSING_MODE_INDEX_AND_SCALE: {
			fprintf(fl, "( , ");
			print_variable(fl, addressing_expression->address_operand2, mode);
			fprintf(fl, ", %ld)", addressing_expression->address_multiplier);
			break;
		}
			
		case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE: {
			print_three_addr_constant(fl, addressing_expression->address_offset);
			fprintf(fl, "( , ");
			print_variable(fl, addressing_expression->address_operand2, mode);
			fprintf(fl, ", %ld)", addressing_expression->address_multiplier);
			break;
		}

		//Should be unreachable but we have it anwyas
		default: {
			fprintf(stderr, "Fatal internal compiler error: unreachable path hit in OIR addressing mode printer of %s\n", addressing_mode_to_string(addressing_expression->addressing_mode));
			exit(1);
		}
	}
}


/**
 * Pretty print a three address code statement
 *
*/
void print_three_addr_code_stmt(FILE* fl, instruction_t* stmt){
	//Go based on what our statatement class is
	switch(stmt->statement_type){
		case THREE_ADDR_CODE_BIN_OP_STMT:
			//This one comes first
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);

			//Then the arrow
			fprintf(fl, " <- ");

			//Now we'll do the first and second operands
			print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);
			fprintf(fl, " %s ", op_to_string(stmt->op));

			/**
			 * If we have *no* memory access, then just print operand 2. Otherwise,
			 * we do have memory access, and we'll need to print out our addressing
			 * mode expression
			 */
			if(stmt->memory_access_type == NO_MEMORY_ACCESS){
				print_variable(fl, stmt->operands.oir.operand2, PRINTING_VAR_INLINE);
			
			/**
			 * The addressing operation would come as a source
			 */
			} else {
				printf("LOAD ");
				print_OIR_addressing_mode_expression(fl, &(stmt->operands.oir.source_address_expression), PRINTING_VAR_INLINE);
			}

			//And end it out here
			fprintf(fl, "\n");
			break;

		case THREE_ADDR_CODE_SETNE_STMT:
			fprintf(fl, "setne ");

			//And then the var
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);

			fprintf(fl, "\n");
			break;

		case THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT:
			//This one comes first
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);

			//Then the arrow
			fprintf(fl, " <- ");

			//Now we'll do the first and second operands
			print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);
			fprintf(fl, " %s ", op_to_string(stmt->op));

			//Print the constant out
			print_three_addr_constant(fl, stmt->operands.oir.constant_operand);

			//We need a newline here
			fprintf(fl, "\n");
			break;

		case THREE_ADDR_CODE_ASSN_STMT:
			//We'll print out the left and right ones here
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);
			fprintf(fl, " <- ");
			print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);
			fprintf(fl, "\n");
			break;

		case THREE_ADDR_CODE_MEMORY_REGION_INITIALIZATION:
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);
			fprintf(fl, " <- initialize memory region\n");
			break;

		case THREE_ADDR_CODE_TRUNCATING_ASSN_STMT:
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);
			fprintf(fl, " <-(TRUNCATE)- ");
			print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);
			fprintf(fl, "\n");
			break;

		/**
		 * Specialized memory copy statement. This exists for deep
		 * copies from struct to struct or union to union
		 *
		 * Memory copy instructions store the source and destination as
		 * addressing expresions. They are unique among statements in this way
		 */
		case THREE_ADDR_CODE_MEMORY_COPY_STATEMENT:
			fprintf(fl, "memory copy %ld bytes ", stmt->optional_storage.byte_amount_to_copy);
			print_OIR_addressing_mode_expression(fl, &(stmt->operands.oir.destination_address_expression), PRINTING_VAR_INLINE);
			fprintf(fl, " <- ");
			print_OIR_addressing_mode_expression(fl, &(stmt->operands.oir.source_address_expression), PRINTING_VAR_INLINE);
			fprintf(fl, "\n");
			break;

		//Special kind of statement for things like "if(x)"
		case THREE_ADDR_CODE_TEST_IF_NOT_ZERO_STMT:
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);
			fprintf(fl, " <- Test if not zero ");
			
			//Print out either the constant or what is being tested
			if(stmt->operands.oir.operand1 != NULL){
				print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);
			} else {
				print_three_addr_constant(fl, stmt->operands.oir.constant_operand);
			}

			fprintf(fl, "\n");

			break;

		case THREE_ADDR_CODE_ASSN_CONST_STMT:
			//First print out the assignee
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);
			fprintf(fl, " <- ");

			//Print the constant out
			print_three_addr_constant(fl, stmt->operands.oir.constant_operand);
			//Newline needed
			fprintf(fl, "\n");
			break;

		case THREE_ADDR_CODE_RET_STMT:
			fprintf(fl, "ret ");

			//If it has a returned variable
			if(stmt->operands.oir.operand1 != NULL){
				print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);
			}
			
			fprintf(fl, "\n");
			break;

		case THREE_ADDR_CODE_RAISE_STMT:
			fprintf(fl, "raise ");
			print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);
			fprintf(fl, "\n");
			break;

		/**
		 * These print out as
		 *
		 * store <addressing mode> <- storee
		 *
		 * Store statements use the unified addressing mode architecture
		 */
		case THREE_ADDR_CODE_STORE_STATEMENT:
			fprintf(fl, "store ");

			/**
			 * The addressing mode expression always comes from the destination for stores
			 */
			print_OIR_addressing_mode_expression(fl, &(stmt->operands.oir.destination_address_expression), PRINTING_VAR_INLINE);
			fprintf(fl, " <- ");

			//Finally the storee(op1 or constant operand)
			if(stmt->operands.oir.operand1 != NULL){
				print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);
			} else {
				print_three_addr_constant(fl, stmt->operands.oir.constant_operand);
			}
			fprintf(fl, "\n");
			break;


		/**
		 * These print out like
		 *
		 * Load statements utilize the addressing mode architecture
		 */
		case THREE_ADDR_CODE_LOAD_STATEMENT:
			fprintf(fl, "load ");
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);
			fprintf(fl, " <- "); 

			/**
			 * The addressing mode expression always comes from the source for loads
			 */
			print_OIR_addressing_mode_expression(fl, &(stmt->operands.oir.source_address_expression), PRINTING_VAR_INLINE);
			fprintf(fl, "\n");
			break;

		case THREE_ADDR_CODE_JUMP_STMT:
			//Then print out the block label
			fprintf(fl, "jmp .L%d\n", ((basic_block_t*)(stmt->branch_info.if_block))->block_id);
			break;

		//Branch statements represent the ends of blocks
		case THREE_ADDR_CODE_BRANCH_STMT:
			fprintf(fl, "%s .L%d else .L%d\n", branch_type_to_string(stmt->branch_info.branch_type), ((basic_block_t*)(stmt->branch_info.if_block))->block_id, ((basic_block_t*)(stmt->branch_info.else_block))->block_id);
			break;

		case THREE_ADDR_CODE_FUNC_CALL:
			//First we'll print out the assignment, if one exists
			if(stmt->operands.oir.assignee != NULL){
				//Print the variable and assop out
				print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);

				if(stmt->call_storage.error_assignee != NULL){
					fprintf(fl, ", ");
					print_variable(fl, stmt->call_storage.error_assignee, PRINTING_VAR_INLINE);
				}

				fprintf(fl, " <- ");

			} else if(stmt->call_storage.error_assignee != NULL){
				fprintf(fl, "void, ");
				print_variable(fl, stmt->call_storage.error_assignee, PRINTING_VAR_INLINE);
				fprintf(fl, " <- ");
			}

			//No matter what, we'll need to see the "call" keyword, followed by the function name
			fprintf(fl, "call %s", stmt->call_storage.called_function->func_name.string);

			/**
			 * Function call statements may or may not have been fully lowered into OIR by the
			 * time we go to print them. The flag inside of the optional storage is what
			 * keeps track of this for us
			 */
			if(stmt->call_storage.has_been_lowered == FALSE){
				print_parameter_results_array(fl, &(stmt->call_storage.parameter_results), PRINTING_VAR_INLINE);

			/**
			 * If we've updated it to the point where it's using the regular parameters
			 * array we can go through and print that out
			 */
			} else {
				print_parameter_array(fl, &(stmt->parameters.function_call_parameters), PRINTING_VAR_INLINE);
			}

			fprintf(fl, "\n");
			break;

		case THREE_ADDR_CODE_INDIRECT_FUNC_CALL:
			//First we'll print out the assignment, if one exists
			if(stmt->operands.oir.assignee != NULL){
				//Print the variable and assop out
				print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);

				if(stmt->call_storage.error_assignee != NULL){
					fprintf(fl, ", ");
					print_variable(fl, stmt->call_storage.error_assignee, PRINTING_VAR_INLINE);
				}

				fprintf(fl, " <- ");

			} else if(stmt->call_storage.error_assignee != NULL){
				fprintf(fl, "void, ");
				print_variable(fl, stmt->call_storage.error_assignee, PRINTING_VAR_INLINE);
				fprintf(fl, " <- ");
			}

			/**
			 * Print out the call and the variable
			 */
			fprintf(fl, "call *");
			print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);

			/**
			 * Function call statements may or may not have been fully lowered into OIR by the
			 * time we go to print them. The flag inside of the optional storage is what
			 * keeps track of this for us
			 */
			if(stmt->call_storage.has_been_lowered == FALSE){
				print_parameter_results_array(fl, &(stmt->call_storage.parameter_results), PRINTING_VAR_INLINE);

			/**
			 * If we've updated it to the point where it's using the regular parameters
			 * array we can go through and print that out
			 */
			} else {
				print_parameter_array(fl, &(stmt->parameters.function_call_parameters), PRINTING_VAR_INLINE);
			}

			fprintf(fl, "\n");
			break;

		case THREE_ADDR_CODE_SYSTEM_CALL_STMT: {
			fprintf(fl, "syscall");
			if(stmt->call_storage.has_been_lowered == FALSE){
				print_parameter_results_array(fl, &(stmt->call_storage.parameter_results), PRINTING_VAR_INLINE);
			} else {
				print_parameter_array(fl, &(stmt->parameters.function_call_parameters), PRINTING_VAR_INLINE);
			}

			fprintf(fl, "\n");
			break;
		}

		case THREE_ADDR_CODE_CONDITIONAL_MOVEMENT_STMT:
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);

			switch(stmt->movement_type){
				case MOVE_E:
					fprintf(fl, " <- move_E ");
					break;

				case MOVE_NE:
					fprintf(fl, " <- move_NE ");
					break;

				case MOVE_Z:
					fprintf(fl, " <- move_Z ");
					break;

				case MOVE_NZ:
					fprintf(fl, " <- move_NZ ");
					break;

				case MOVE_A:
					fprintf(fl, " <- move_A ");
					break;

				case MOVE_AE:
					fprintf(fl, " <- move_AE ");
					break;

				case MOVE_B:
					fprintf(fl, " <- move_B ");
					break;

				case MOVE_BE:
					fprintf(fl, " <- move_BE ");
					break;

				case MOVE_L:
					fprintf(fl, " <- move_L ");
					break;

				case MOVE_LE:
					fprintf(fl, " <- move_LE ");
					break;

				case MOVE_G:
					fprintf(fl, " <- move_G ");
					break;

				case MOVE_GE:
					fprintf(fl, " <- move_GE ");
					break;

				default:
					fprintf(stderr, "Fatal internal compiler error. Unrecognized conditional movement type detected\n");
					exit(1);
			}

			print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);
			fprintf(fl, " else ");

			if(stmt->operands.oir.constant_operand == NULL){
				print_variable(fl, stmt->operands.oir.operand2, PRINTING_VAR_INLINE);
			} else {
				print_three_addr_constant(fl, stmt->operands.oir.constant_operand);
			}

			fprintf(fl, "\n");
			break;
		
		case THREE_ADDR_CODE_INC_STMT:
			fprintf(fl, "inc ");
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);
			fprintf(fl, " /* source ");
			print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);
			fprintf(fl, " */\n");
			break;

		case THREE_ADDR_CODE_DEC_STMT:
			fprintf(fl, "dec ");
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);
			fprintf(fl, " /* source ");
			print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);
			fprintf(fl, " */\n");
			break;

		case THREE_ADDR_CODE_BITWISE_NOT_STMT:
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);
			fprintf(fl, " <- not ");
			print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);
			fprintf(fl, "\n");
			break;

		case THREE_ADDR_CODE_NEG_STATEMENT:
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);
			fprintf(fl, " <- neg ");
			print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);
			fprintf(fl, "\n");
			break;

		case THREE_ADDR_CODE_LOGICAL_NOT_STMT:
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);
			//We will use a sequence of commands to do this
			fprintf(fl, " <- logical_not ");
			print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);
			fprintf(fl, "\n");
			break;

		case THREE_ADDR_CODE_ASM_INLINE_STMT:
			//Should already have a trailing newline
			fprintf(fl, "%s\n", stmt->optional_storage.inlined_assembly.string);
			break;

		case THREE_ADDR_CODE_IDLE_STMT:
			//Just print a nop
			fprintf(fl, "nop\n");
			break;

		case THREE_ADDR_CODE_LEA_STMT:
			//Var name comes first
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);

			/**
			 * Let the helper do the printing for us here. Lea's only ever have source address expressions
			 */
			fprintf(fl, " <- lea ");
			print_OIR_addressing_mode_expression(fl, &(stmt->operands.oir.source_address_expression), PRINTING_VAR_INLINE);
			fprintf(fl, "\n");
			break;


		case THREE_ADDR_CODE_PHI_STMT:
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_BLOCK_HEADER);
			fprintf(fl, " <- PHI");
			print_phi_parameter_array(fl, &(stmt->parameters.phi_parameters), PRINTING_VAR_BLOCK_HEADER);
			fprintf(fl, "\n");
			break;

		/**
		 * Indirect jump statements carry all of the operands that they need with them for the
		 * address calculation and the jump itself
		 *
		 * NOTE: indirect jump statements only have destination address expressions
		 */
		case THREE_ADDR_CODE_INDIRECT_JUMP_STMT:
			//Print out the jump offset
			fprintf(fl, "jmp *.JT%d(, ", ((jump_table_t*)(stmt->branch_info.if_block))->jump_table_id);

			/**
			 * A bit unique here - unlike regular addressing mode expressions we print
			 * this one out directly without using the helper due to its unqiueness
			 */
			print_variable(fl, stmt->operands.oir.destination_address_expression.address_operand2, PRINTING_VAR_INLINE);
			fprintf(fl, " ,%ld)\n", stmt->operands.oir.destination_address_expression.address_multiplier);

			break;

		case THREE_ADDR_CODE_CLEAR_STMT:
			fprintf(fl, "clear_register ");
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);
			fprintf(fl, "\n");
			break;

		case THREE_ADDR_CODE_STACK_ALLOCATION_STMT:
			fprintf(fl, "Stack Allocate <- ");
			print_three_addr_constant(fl, stmt->operands.oir.constant_operand);
			fprintf(fl, " bytes\n");
			break;

		case THREE_ADDR_CODE_STACK_DEALLOCATION_STMT:
			fprintf(fl, "Stack Deallocate <- ");
			print_three_addr_constant(fl, stmt->operands.oir.constant_operand);
			fprintf(fl, " bytes\n");
			break;

		case THREE_ADDR_CODE_ELABORATIVE_PARAM_OFFSET:
			print_variable(fl, stmt->operands.oir.assignee, PRINTING_VAR_INLINE);
			fprintf(fl, " <- Starting Offset of Elaborative Param <");
			print_variable(fl, stmt->operands.oir.operand1, PRINTING_VAR_INLINE);
			fprintf(fl, ">\n");
			break;

		case THREE_ADDR_CODE_INITIALIZER_STMT:
			print_OIR_addressing_mode_expression(fl, &(stmt->operands.oir.destination_address_expression), PRINTING_VAR_INLINE);
			fprintf(fl, " <- initialize from ");
			print_initializer(fl, stmt->operands.oir.initializer_operand, PRINTING_VAR_INLINE);
			fprintf(fl, "\n");
			break;

		default:
			printf("UNKNOWN TYPE\n");
			break;
	}
}


/**
 * Print a constant as an immediate($ prefixed) value
 */
static void print_immediate_value(FILE* fl, three_addr_const_t* constant){
	switch(constant->const_type){
		case BYTE_CONST:
			fprintf(fl, "$%d", constant->constant_value.signed_byte_constant);
			break;
		case BYTE_CONST_FORCE_U:
			fprintf(fl, "$%d", constant->constant_value.unsigned_byte_constant);
			break;
		case SHORT_CONST:
			fprintf(fl, "$%d", constant->constant_value.signed_short_constant);
			break;
		case SHORT_CONST_FORCE_U:
			fprintf(fl, "$%d", constant->constant_value.unsigned_short_constant);
			break;
		case INT_CONST:
			fprintf(fl, "$%d", constant->constant_value.signed_integer_constant);
			break;
		case INT_CONST_FORCE_U:
			fprintf(fl, "$%d", constant->constant_value.unsigned_integer_constant);
			break;
		case LONG_CONST:
			fprintf(fl, "$%ld", constant->constant_value.signed_long_constant);
			break;
		case LONG_CONST_FORCE_U:
			fprintf(fl, "$%ld", constant->constant_value.unsigned_long_constant);
			break;
		case CHAR_CONST:
			fprintf(fl, "$%d", constant->constant_value.char_constant);
			break;

		/**
		 * This special kind of constant value is going to survive until after
		 * we do register allocation. We will print it out symbolically until then
		 */
		case STACK_PASSED_PARAM_OFFSET:
			fprintf(fl, "<Stack Passed Offset Region %d", constant->constant_value.parameter_passed_stack_region->stack_region_id);

			//We're able to have adjustments in here. If we do, print that out too
			if(constant->constant_adjustment != 0){
				fprintf(fl, " adjusted by %ld", constant->constant_adjustment);
			}

			//Now the ending
			fprintf(fl, ">");

			break;

		//To avoid compiler complaints
		default:
			printf("Fatal internal compiler error: unreachable immediate value type hit\n");
			exit(1);
	}
}


/**
 * Print a constant as an immediate(not $ prefixed) value
 */
static void print_immediate_value_no_prefix(FILE* fl, three_addr_const_t* constant){
	switch(constant->const_type){
		case BYTE_CONST:
			if(constant->constant_value.signed_byte_constant != 0){
				fprintf(fl, "%d", constant->constant_value.signed_byte_constant);
			}
			break;
		case BYTE_CONST_FORCE_U:
			if(constant->constant_value.unsigned_byte_constant != 0){
				fprintf(fl, "%d", constant->constant_value.unsigned_byte_constant);
			}
			break;
		case SHORT_CONST:
			if(constant->constant_value.signed_short_constant != 0){
				fprintf(fl, "%d", constant->constant_value.signed_short_constant);
			}
			break;
		case SHORT_CONST_FORCE_U:
			if(constant->constant_value.unsigned_short_constant != 0){
				fprintf(fl, "%d", constant->constant_value.unsigned_short_constant);
			}
			break;
		case INT_CONST:
			if(constant->constant_value.signed_integer_constant != 0){
				fprintf(fl, "%d", constant->constant_value.signed_integer_constant);
			}
			break;
		case INT_CONST_FORCE_U:
			if(constant->constant_value.unsigned_integer_constant != 0){
				fprintf(fl, "%d", constant->constant_value.unsigned_integer_constant);
			}
			break;
		case LONG_CONST:
			if(constant->constant_value.signed_long_constant != 0){
				fprintf(fl, "%ld", constant->constant_value.signed_long_constant);
			}
			break;
		case LONG_CONST_FORCE_U:
			if(constant->constant_value.unsigned_long_constant != 0){
				fprintf(fl, "%ld", constant->constant_value.unsigned_long_constant);
			}
			break;
		case CHAR_CONST:
			if(constant->constant_value.char_constant != 0){
				fprintf(fl, "%d", constant->constant_value.char_constant);
			}
			break;

		/**
		 * This special kind of constant value is going to survive until after
		 * we do register allocation. We will print it out symbolically until then
		 */
		case STACK_PASSED_PARAM_OFFSET:
			fprintf(fl, "<Stack Passed Offset Region %d", constant->constant_value.parameter_passed_stack_region->stack_region_id);

			//We're able to have adjustments in here. If we do, print that out too
			if(constant->constant_adjustment != 0){
				fprintf(fl, " adjusted by %ld", constant->constant_adjustment);
			}

			//Now the ending
			fprintf(fl, ">");
			break;

		//To avoid compiler complaints
		default:
			printf("Fatal internal compiler error: unreachable immediate value type hit\n");
			exit(1);
	}
}


/**
 * Print out an x86 addressing mode expression. This is specifically just for x86 instructions, there is a separate
 * version for regular OIR instructions
 */
static void print_x86_addressing_mode_expression(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch (instruction->operands.x86.addressing_mode) {
		/**
		 * This is the case where we only have a deref
		 */
		case ADDRESSING_MODE_BASE_ADDRESS_ONLY:
			fprintf(fl, "(");
			print_variable(fl, instruction->operands.x86.address_register1, mode);
			fprintf(fl, ")");

			break;

		/**
		 * Global var address calculation. Remember that the rip-relative address
		 * is in address calc reg2
		 */
		case ADDRESSING_MODE_RIP_RELATIVE:
			//There are different ways that this can go(t)
			switch(instruction->operands.x86.rip_offset_var->variable_type){
				case VARIABLE_TYPE_LOCAL_CONSTANT:
					fprintf(fl, ".LC%d", instruction->operands.x86.rip_offset_var->associated_memory_region.local_constant->local_constant_id);
					break;
				case VARIABLE_TYPE_FUNCTION_ADDRESS:
					fprintf(fl, "%s", instruction->operands.x86.rip_offset_var->associated_memory_region.rip_relative_function->func_name.string);
					break;
				default:
					fprintf(fl, "%s", instruction->operands.x86.rip_offset_var->linked_var->var_name.string);
					break;
			}

			//Print the actual string name of the variable - no SSA and no registers
			fprintf(fl, "(");
			print_variable(fl, instruction->operands.x86.address_register1, mode);
			fprintf(fl, ")");

		   	break;

		/**
		 * Global var address calculation with offset. Again recall that the rip-relative
		 * address is stored in the second address register
		 */
		case ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET:
			print_immediate_value_no_prefix(fl, instruction->operands.x86.address_offset);
			//There are different ways that this can go
			switch(instruction->operands.x86.rip_offset_var->variable_type){
				case VARIABLE_TYPE_LOCAL_CONSTANT:
					fprintf(fl, "+.LC%d", instruction->operands.x86.rip_offset_var->associated_memory_region.local_constant->local_constant_id);
					break;
				case VARIABLE_TYPE_FUNCTION_ADDRESS:
					fprintf(fl, "%s", instruction->operands.x86.rip_offset_var->associated_memory_region.rip_relative_function->func_name.string);
					break;
				default:
					fprintf(fl, "+%s", instruction->operands.x86.rip_offset_var->linked_var->var_name.string);
					break;
			}
			fprintf(fl, "(");
			//This will be the instruction pointer
			print_variable(fl, instruction->operands.x86.address_register1, mode);
			fprintf(fl, ")");

		   	break;

		/**
		 * If we get here, that means we have this kind
		 * of address mode
		 *
		 * (%rax, %rbx, 2)
		 * (address_calc_reg1, address_calc_reg2, lea_mult)
		 */
		case ADDRESSING_MODE_REGISTERS_AND_SCALE:
			fprintf(fl, "(");
			print_variable(fl, instruction->operands.x86.address_register1, mode);
			fprintf(fl, ", ");
			print_variable(fl, instruction->operands.x86.address_register2, mode);
			fprintf(fl, ", ");
			fprintf(fl, "%ld", instruction->operands.x86.address_multiplier);
			fprintf(fl, ")");
			break;

		case ADDRESSING_MODE_OFFSET_ONLY:
			//Only print this if it's not 0
			print_immediate_value_no_prefix(fl, instruction->operands.x86.address_offset);
			fprintf(fl, "(");
			print_variable(fl, instruction->operands.x86.address_register1, mode);
			fprintf(fl, ")");
			break;

		case ADDRESSING_MODE_REGISTERS_ONLY:
			fprintf(fl, "(");
			print_variable(fl, instruction->operands.x86.address_register1, mode);
			fprintf(fl, ", ");
			print_variable(fl, instruction->operands.x86.address_register2, mode);
			fprintf(fl, ")");
			break;

		case ADDRESSING_MODE_REGISTERS_AND_OFFSET:
			//Only print this if it's not 0
			print_immediate_value_no_prefix(fl, instruction->operands.x86.address_offset);
			fprintf(fl, "(");
			print_variable(fl, instruction->operands.x86.address_register1, mode);
			fprintf(fl, ", ");
			print_variable(fl, instruction->operands.x86.address_register2, mode);
			fprintf(fl, ")");
			break;

		case ADDRESSING_MODE_REGISTERS_OFFSET_AND_SCALE:
			//Only print this if it's not 0
			print_immediate_value_no_prefix(fl, instruction->operands.x86.address_offset);
			fprintf(fl, "(");
			print_variable(fl, instruction->operands.x86.address_register1, mode);
			fprintf(fl, ", ");
			print_variable(fl, instruction->operands.x86.address_register2, mode);
			fprintf(fl, ", %ld)", instruction->operands.x86.address_multiplier);
			break;

		//Index is in address calc reg 2 for this
		case ADDRESSING_MODE_INDEX_AND_SCALE:
			fprintf(fl, "( , ");
			print_variable(fl, instruction->operands.x86.address_register2, mode);
			fprintf(fl, ", %ld)", instruction->operands.x86.address_multiplier);
			break;
			
		//Index is in address calc reg 2 for this
		case ADDRESSING_MODE_INDEX_OFFSET_AND_SCALE:
			print_immediate_value_no_prefix(fl, instruction->operands.x86.address_offset);
			fprintf(fl, "( , ");
			print_variable(fl, instruction->operands.x86.address_register2, mode);
			fprintf(fl, ", %ld)", instruction->operands.x86.address_multiplier);
			break;

		//Default is this fails
		default:
			fprintf(stderr, "Fatal internal compiler error: invalid addressing mode found in instruction printer\n");
			exit(1);
	}
}


/**
 * Print the move instruction corresponding to the code given to the file pointer given
 */
static inline void print_move_instruction(FILE* fl, instruction_type_t instruction_type){
	//What we need to print out here
	switch(instruction_type){
		case MOVQ:
			fprintf(fl, "movq ");
			break;
		case MOVL:
			fprintf(fl, "movl ");
			break;
		case MOVW:
			fprintf(fl, "movw ");
			break;
		case MOVD:
			fprintf(fl, "movd ");
			break;
		case MOVB:
			fprintf(fl, "movb ");
			break;
		case MOVSBW:
			fprintf(fl, "movsbw ");
			break;
		case MOVSBL:
			fprintf(fl, "movsbl ");
			break;
		case MOVSBQ:
			fprintf(fl, "movsbq ");
			break;
		case MOVSWL:
			fprintf(fl, "movswl ");
			break;
		case MOVSWQ:
			fprintf(fl, "movswq ");
			break;
		case MOVSLQ:
			fprintf(fl, "movslq ");
			break;
		case MOVZBW:
			fprintf(fl, "movzbw ");
			break;
		case MOVZBL:
			fprintf(fl, "movzbl ");
			break;
		case MOVZBQ:
			fprintf(fl, "movzbq ");
			break;
		case MOVZWL:
			fprintf(fl, "movzwl ");
			break;
		case MOVZWQ:
			fprintf(fl, "movzwq ");
			break;
		case CMOVEW:
			fprintf(fl, "cmovew ");
			break;
		case CMOVEL:
			fprintf(fl, "cmovel ");
			break;
		case CMOVEQ:
			fprintf(fl, "cmoveq ");
			break;
		case CMOVNEW:
			fprintf(fl, "cmovnew ");
			break;
		case CMOVNEL:
			fprintf(fl, "cmovnel ");
			break;
		case CMOVNEQ:
			fprintf(fl, "cmovneq ");
			break;
		case CMOVGW:
			fprintf(fl, "cmovgw ");
			break;
		case CMOVGL:
			fprintf(fl, "cmovgl ");
			break;
		case CMOVGQ:
			fprintf(fl, "cmovgq ");
			break;
		case CMOVLW:
			fprintf(fl, "cmovlw ");
			break;
		case CMOVLL:
			fprintf(fl, "cmovll ");
			break;
		case CMOVLQ:
			fprintf(fl, "cmovlq ");
			break;
		case CMOVGEW:
			fprintf(fl, "cmovgew ");
			break;
		case CMOVGEL:
			fprintf(fl, "cmovgel ");
			break;
		case CMOVGEQ:
			fprintf(fl, "cmovgeq ");
			break;
		case CMOVLEW:
			fprintf(fl, "cmovlew ");
			break;
		case CMOVLEL:
			fprintf(fl, "cmovlel ");
			break;
		case CMOVLEQ:
			fprintf(fl, "cmovleq ");
			break;
		case CMOVZW:
			fprintf(fl, "cmovzw ");
			break;
		case CMOVZL:
			fprintf(fl, "cmovzl ");
			break;
		case CMOVZQ:
			fprintf(fl, "cmovzq ");
			break;
		case CMOVNZW:
			fprintf(fl, "cmovnzw ");
			break;
		case CMOVNZL:
			fprintf(fl, "cmovnzl ");
			break;
		case CMOVNZQ:
			fprintf(fl, "cmovnzq ");
			break;
		case CMOVAW:
			fprintf(fl, "cmovaw ");
			break;
		case CMOVAL:
			fprintf(fl, "cmoval ");
			break;
		case CMOVAQ:
			fprintf(fl, "cmovaq ");
			break;
		case CMOVAEW:
			fprintf(fl, "cmovaew ");
			break;
		case CMOVAEL:
			fprintf(fl, "cmovael ");
			break;
		case CMOVAEQ:
			fprintf(fl, "cmovaeq ");
			break;
		case CMOVBW:
			fprintf(fl, "cmovbw ");
			break;
		case CMOVBL:
			fprintf(fl, "cmovbl ");
			break;
		case CMOVBQ:
			fprintf(fl, "cmovbq ");
			break;
		case CMOVBEW:
			fprintf(fl, "cmovbew ");
			break;
		case CMOVBEL:
			fprintf(fl, "cmovbel ");
			break;
		case CMOVBEQ:
			fprintf(fl, "cmovbeq ");
			break;
		case CMOVNPW:
			fprintf(fl, "cmovnpw ");
			break;
		case CMOVNPL:
			fprintf(fl, "cmovnpl ");
			break;
		case CMOVNPQ:
			fprintf(fl, "cmovnpq ");
			break;
		case CMOVPW:
			fprintf(fl, "cmovpw ");
			break;
		case CMOVPL:
			fprintf(fl, "cmovpl ");
			break;
		case CMOVPQ:
			fprintf(fl, "cmovpq ");
			break;
		case MOVDQU:
			fprintf(fl, "movdqu ");
			break;
		case MOVDQA:
			fprintf(fl, "movdqa ");
			break;
		//We should never hit this
		default:
			printf("Fatal internal compiler error: unreachable path hit\n");
			exit(1);
	}
}


/**
 * Handle a simple register to register or immediate to register move
 */
static void print_general_purpose_register_to_register_move(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//First thing - print the move instruciton
	print_move_instruction(fl, instruction->instruction_type);

	//Print the appropriate variable here
	if(instruction->operands.x86.source_register1 != NULL){
		print_variable(fl, instruction->operands.x86.source_register1, mode);
	} else {
		print_immediate_value(fl, instruction->operands.x86.source_immediate);
	}

	//Needed comma
	fprintf(fl, ", ");

	//Finally we print the destination
	print_variable(fl, instruction->operands.x86.destination_register, mode);

	//A final newline is needed for all instructions
	fprintf(fl, "\n");
}


/**
 * Handle a complex register(or immediate) to memory move with a complex
 * address offset calculation
 */
static void print_general_purpose_register_to_memory_move(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//First thing - print the move instruciton
	print_move_instruction(fl, instruction->instruction_type);

	//First we'll print out the source
	if(instruction->operands.x86.source_register1 != NULL){
		print_variable(fl, instruction->operands.x86.source_register1, mode);
	} else {
		//Otherwise we have an immediate value source
		print_immediate_value(fl, instruction->operands.x86.source_immediate);
	}

	fprintf(fl, ", ");
	//Let this handle it now
	print_x86_addressing_mode_expression(fl, instruction, mode);
	fprintf(fl, "\n");
}


/**
 * Handle a complex memory to register move with a complex address offset calculation
 */
static void print_general_purpose_memory_to_register_move(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//First thing - print the move instruciton
	print_move_instruction(fl, instruction->instruction_type);
	
	//The address mode expression comes first
	print_x86_addressing_mode_expression(fl, instruction, mode);
	fprintf(fl, ", ");
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Handle a simple register to register or immediate to register move using SSE instructions
 */
static void print_sse_register_to_register_move(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//What we need to print out here
	switch(instruction->instruction_type){
		case MOVSS:
			fprintf(fl, "movss ");
			break;
		case MOVSD:
			fprintf(fl, "movsd ");
			break;
		case MOVAPS:
			fprintf(fl, "movaps ");
			break;
		case MOVUPS:
			fprintf(fl, "movups ");
			break;
		case MOVAPD:
			fprintf(fl, "movapd ");
			break;
		case CVTSS2SD:
			fprintf(fl, "cvtss2sd ");
			break;
		case CVTSD2SS:
			fprintf(fl, "cvtsd2ss ");
			break;
		case CVTTSD2SIL:
			fprintf(fl, "cvttsd2sil ");
			break;
		case CVTTSD2SIQ:
			fprintf(fl, "cvttsd2siq ");
			break;
		case CVTTSS2SIL:
			fprintf(fl, "cvttss2sil ");
			break;
		case CVTTSS2SIQ:
			fprintf(fl, "cvttss2siq ");
			break;
		case CVTSI2SSL:
			fprintf(fl, "cvtsi2ssl ");
			break;
		case CVTSI2SSQ:
			fprintf(fl, "cvtsi2ssq ");
			break;
		case CVTSI2SDL:
			fprintf(fl, "cvtsi2sdl ");
			break;
		case CVTSI2SDQ:
			fprintf(fl, "cvtsi2sdq ");
			break;
		//We should never hit this
		default:
			printf("Fatal internal compiler error: unreachable path hit\n");
			exit(1);
	}

	//Print the appropriate variable here. There are no immediate values
	//that may be produced by SSE, but we'll keep the optionality here
	if(instruction->operands.x86.source_register1 != NULL){
		print_variable(fl, instruction->operands.x86.source_register1, mode);
	} else {
		print_immediate_value(fl, instruction->operands.x86.source_immediate);
	}

	//Needed comma
	fprintf(fl, ", ");

	//Finally we print the destination
	print_variable(fl, instruction->operands.x86.destination_register, mode);

	//A final newline is needed for all instructions
	fprintf(fl, "\n");
}


/**
 * Handle a complex register(or immediate) to memory move with a complex
 * address offset calculation for SSE instructions
 */
static void print_sse_register_to_memory_move(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//What we need to print out here
	switch(instruction->instruction_type){
		case MOVSS:
			fprintf(fl, "movss ");
			break;
		case MOVSD:
			fprintf(fl, "movsd ");
			break;
		case MOVAPS:
			fprintf(fl, "movaps ");
			break;
		case MOVUPS:
			fprintf(fl, "movups ");
			break;
		case MOVAPD:
			fprintf(fl, "movapd ");
			break;
		case CVTSS2SD:
			fprintf(fl, "cvtss2sd ");
			break;
		case CVTSD2SS:
			fprintf(fl, "cvtsd2ss ");
			break;
		case CVTTSD2SIL:
			fprintf(fl, "cvttsd2sil ");
			break;
		case CVTTSD2SIQ:
			fprintf(fl, "cvttsd2siq ");
			break;
		case CVTTSS2SIL:
			fprintf(fl, "cvttss2sil ");
			break;
		case CVTTSS2SIQ:
			fprintf(fl, "cvttss2siq ");
			break;
		case CVTSI2SSL:
			fprintf(fl, "cvtsi2ssl ");
			break;
		case CVTSI2SSQ:
			fprintf(fl, "cvtsi2ssq ");
			break;
		case CVTSI2SDL:
			fprintf(fl, "cvtsi2sdl ");
			break;
		case CVTSI2SDQ:
			fprintf(fl, "cvtsi2sdq ");
			break;
		//We should never hit this
		default:
			printf("Fatal internal compiler error: unreachable path hit\n");
			exit(1);
	}

	//First we'll print out the source
	if(instruction->operands.x86.source_register1 != NULL){
		print_variable(fl, instruction->operands.x86.source_register1, mode);
	} else {
		//Otherwise we have an immediate value source
		print_immediate_value(fl, instruction->operands.x86.source_immediate);
	}
	
	fprintf(fl, ", ");
	//Let this handle it now
	print_x86_addressing_mode_expression(fl, instruction, mode);
	fprintf(fl, "\n");
}


/**
 * Handle a complex memory to register move with a complex address offset calculation for SSE
 * instructions
 */
static void print_sse_memory_to_register_move(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//What we need to print out here
	switch(instruction->instruction_type){
		case MOVSS:
			fprintf(fl, "movss ");
			break;
		case MOVSD:
			fprintf(fl, "movsd ");
			break;
		case MOVAPS:
			fprintf(fl, "movaps ");
			break;
		case MOVUPS:
			fprintf(fl, "movups ");
			break;
		case MOVAPD:
			fprintf(fl, "movapd ");
			break;
		case CVTSS2SD:
			fprintf(fl, "cvtss2sd ");
			break;
		case CVTSD2SS:
			fprintf(fl, "cvtsd2ss ");
			break;
		case CVTTSD2SIL:
			fprintf(fl, "cvttsd2sil ");
			break;
		case CVTTSD2SIQ:
			fprintf(fl, "cvttsd2siq ");
			break;
		case CVTTSS2SIL:
			fprintf(fl, "cvttss2sil ");
			break;
		case CVTTSS2SIQ:
			fprintf(fl, "cvttss2siq ");
			break;
		case CVTSI2SSL:
			fprintf(fl, "cvtsi2ssl ");
			break;
		case CVTSI2SSQ:
			fprintf(fl, "cvtsi2ssq ");
			break;
		case CVTSI2SDL:
			fprintf(fl, "cvtsi2sdl ");
			break;
		case CVTSI2SDQ:
			fprintf(fl, "cvtsi2sdq ");
			break;
		//We should never hit this
		default:
			printf("Fatal internal compiler error: unreachable path hit\n");
			exit(1);
	}
	
	//The address mode expression comes firsj
	print_x86_addressing_mode_expression(fl, instruction, mode);
	fprintf(fl, ", ");
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print out an inc instruction
 */
static void print_inc_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case INCQ:
			fprintf(fl, "incq ");
			break;
		case INCL:
			fprintf(fl, "incl ");
			break;
		case INCW:
			fprintf(fl, "incw ");
			break;
		case INCB:
			fprintf(fl, "incb ");
			break;
		default:
			break;
	}

	print_variable(fl, instruction->operands.x86.destination_register, mode);

	//Show this if we're in the intermediate mode
	if(mode == PRINTING_LIVE_RANGES){
		printf(" /* SOURCE ");
		print_variable(fl, instruction->operands.x86.source_register1, mode);
		printf(" */ ");
	}

	fprintf(fl, "\n");
}


/**
 * Print out a conversion instruction
 *
 * Always goes RAX := sign extend RDX:RAX
 */
static void print_conversion_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case CQTO:
			fprintf(fl, "cqto /* Source: ");
			break;
		case CLTD:
			fprintf(fl, "cltd /* Source: ");
			break;
		case CWTL:
			fprintf(fl, "cwtl /* Source: ");
			break;
		case CBTW:
			fprintf(fl, "cbtw /* Source: ");
			break;
		default:
			break;
	}

	print_variable(fl, instruction->operands.x86.source_register1, mode);
	fprintf(fl, "--> ");
	//Print the appropriate bitfield mapping for the destination
	print_variable(fl, instruction->operands.x86.destination_register2, mode);
	fprintf(fl, ":");
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "*/\n");
}



/**
 * Print out an dec instruction
 */
static void print_dec_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case DECQ:
			fprintf(fl, "decq ");
			break;
		case DECL:
			fprintf(fl, "decl ");
			break;
		case DECW:
			fprintf(fl, "decw ");
			break;
		case DECB:
			fprintf(fl, "decb ");
			break;
		default:
			break;
	}

	print_variable(fl, instruction->operands.x86.destination_register, mode);

	//Show this if we're in the intermediate mode
	if(mode == PRINTING_LIVE_RANGES){
		printf(" /* SOURCE ");
		print_variable(fl, instruction->operands.x86.source_register1, mode);
		printf(" */ ");
	}

	fprintf(fl, "\n");
}


/**
 * Print an usigned multiplication instruction, in all the forms it can take
 *
 * NOTE: IMPLICIT SOURCES ARE ALWAYS IN SOURCE REGISTER 1
 */
static void print_unsigned_multiplication_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//First we'll print out the appropriate variety of addition
	switch(instruction->instruction_type){
		case MULB:
			fprintf(fl, "mulb ");
			break;
		case MULW:
			fprintf(fl, "mulw ");
			break;
		case MULL:
			fprintf(fl, "mull ");
			break;
		case MULQ:
			fprintf(fl, "mulq ");
			break;
		//We'll never get here, just to stop the compiler from complaining
		default:
			break;
	}

	/**
	 * There are 2 options here for our explicit source:
	 * 	1.) We could have a variable in the second source register
	 * 	2.) We could have an addressing mode expression
	 */
	if(instruction->memory_access_type == NO_MEMORY_ACCESS){
		print_variable(fl, instruction->operands.x86.source_register2, mode);
	} else {
		print_x86_addressing_mode_expression(fl, instruction, mode);
	}

	//Print where this went
	fprintf(fl, " /* Implicit Source: ");
	//Print out the implied source
	print_variable(fl, instruction->operands.x86.source_register1, mode);

	//Print where this went
	fprintf(fl, " -->  ");
	//Print this mode
	print_variable(fl, instruction->operands.x86.destination_register2, mode);
	fprintf(fl, ":");
	print_variable(fl, instruction->operands.x86.destination_register, mode);

	fprintf(fl, " */\n");
}


/**
 * Print a signed multiplication instruction, in all the forms it can take
 */
static void print_signed_multiplication_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//First we'll print out the appropriate variety of addition
	switch(instruction->instruction_type){
		case IMULB:
			fprintf(fl, "imulb ");
			break;
		case IMULW:
			fprintf(fl, "imulw ");
			break;
		case IMULL:
			fprintf(fl, "imull ");
			break;
		case IMULQ:
			fprintf(fl, "imulq ");
			break;
		//We'll never get here, just to stop the compiler from complaining
		default:
			break;
	}

	/**
	 * We may have a register, immediate *or* memory destination
	 * source and we need to account for all of that here
	 */
	if(instruction->memory_access_type == NO_MEMORY_ACCESS){
		if(instruction->operands.x86.source_register1 != NULL){
			print_variable(fl, instruction->operands.x86.source_register1, mode);
		} else {
			print_immediate_value(fl, instruction->operands.x86.source_immediate);
		}

	} else {
		print_x86_addressing_mode_expression(fl, instruction, mode);
	}

	//Needed comma
	fprintf(fl, ", ");

	//Now print our destination
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print a division instruction, in all the forms it can take
 */
static void print_division_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//First we'll print out the appropriate variety of addition
	switch(instruction->instruction_type){
		case DIVB:
			fprintf(fl, "divb ");
			break;
		case DIVW:
			fprintf(fl, "divw ");
			break;
		case DIVL:
			fprintf(fl, "divl ");
			break;
		case DIVQ:
			fprintf(fl, "divq ");
			break;
		case IDIVB:
			fprintf(fl, "idivb ");
			break;
		case IDIVW:
			fprintf(fl, "idivw ");
			break;
		case IDIVL:
			fprintf(fl, "idivl ");
			break;
		case IDIVQ:
			fprintf(fl, "idivq ");
			break;
		//We'll never get here, just to stop the compiler from complaining
		default:
			break;
	}

	/**
	 * If we have no memory access, we will print out the second source register. Otherwise
	 * we'll print out the addressing mode operation
	 */
	if(instruction->memory_access_type == NO_MEMORY_ACCESS){
		print_variable(fl, instruction->operands.x86.source_register2, mode);
	} else {
		print_x86_addressing_mode_expression(fl, instruction, mode);
	}

	//Print the implied source
	fprintf(fl, " /* Dividend: ");
	
	/**
	 * The dividend always comes from source register 1 and occasionally the higher
	 * order dividend bits
	 */
	if(instruction->operands.x86.higher_order_dividend_bits != NULL){
		print_variable(fl, instruction->operands.x86.higher_order_dividend_bits, mode);
		fprintf(fl, ":");
	}

	print_variable(fl, instruction->operands.x86.source_register1, mode);

	//Print out both the quotient and the remainder
	fprintf(fl, " --> Quotient: ");
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, ", Remainder: ");
	print_variable(fl, instruction->operands.x86.destination_register2, mode);
	fprintf(fl, " */\n");
}


/**
 * Print an addition instruction, in all the forms it can take
 */
static void print_addition_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//First we'll print out the appropriate variety of addition
	switch(instruction->instruction_type){
		case ADDB:
			fprintf(fl, "addb ");
			break;
		case ADDW:
			fprintf(fl, "addw ");
			break;
		case ADDL:
			fprintf(fl, "addl ");
			break;
		case ADDQ:
			fprintf(fl, "addq ");
			break;
		//We'll never get here, just to stop the compiler from complaining
		default:
			break;
	}

	/**
	 * If we do not have any memory access, then we may have a constant or register
	 * source operand. Otherwise, we will have an addressing mode expression for 
	 * the source
	 */
	if(instruction->memory_access_type == NO_MEMORY_ACCESS){
		if(instruction->operands.x86.source_register1 != NULL){
			print_variable(fl, instruction->operands.x86.source_register1, mode);
		} else {
			print_immediate_value(fl, instruction->operands.x86.source_immediate);
		}

	} else {
		print_x86_addressing_mode_expression(fl, instruction, mode);
	}

	//Needed comma
	fprintf(fl, ", ");

	//Now print our destination
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print an addition instruction, in all the forms it can take
 */
static inline void print_sse_addition_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//First we'll print out the appropriate variety of addition
	switch(instruction->instruction_type){
		case ADDSS:
			fprintf(fl, "addss ");
			break;
		case ADDSD:
			fprintf(fl, "addsd ");
			break;
		//We'll never get here, just to stop the compiler from complaining
		default:
			break;
	}

	//We either have a source register or we have an addressing operation
	if(instruction->memory_access_type == NO_MEMORY_ACCESS){
		print_variable(fl, instruction->operands.x86.source_register1, mode);
	} else {
		print_x86_addressing_mode_expression(fl, instruction, mode);
	}

	//Needed comma
	fprintf(fl, ", ");

	//Now print our destination
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print a subtraction instruction, in all the forms it can take
 */
static void print_subtraction_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//First we'll print out the appropriate variety of subtraction 
	switch(instruction->instruction_type){
		case SUBB:
			fprintf(fl, "subb ");
			break;
		case SUBW:
			fprintf(fl, "subw ");
			break;
		case SUBL:
			fprintf(fl, "subl ");
			break;
		case SUBQ:
			fprintf(fl, "subq ");
			break;
		//We'll never get here, just to stop the compiler from complaining
		default:
			break;
	}

	//If we have no memory access then print out the source register or immediate source
	if(instruction->memory_access_type == NO_MEMORY_ACCESS){
		//Print the appropriate variable here
		if(instruction->operands.x86.source_register1 != NULL){
			print_variable(fl, instruction->operands.x86.source_register1, mode);
		} else {
			print_immediate_value(fl, instruction->operands.x86.source_immediate);
		}

	//Otherwise there won't be a source register and instead we'll have an addressing operation
	} else {
		print_x86_addressing_mode_expression(fl, instruction, mode);
	}

	//Needed comma
	fprintf(fl, ", ");

	//Now print our destination
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print a subtraction instruction, in all the forms it can take
 */
static inline void print_sse_subtraction_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//First we'll print out the appropriate variety of subtraction 
	switch(instruction->instruction_type){
		case SUBSS:
			fprintf(fl, "subss ");
			break;
		case SUBSD:
			fprintf(fl, "subsd ");
			break;
		//We'll never get here, just to stop the compiler from complaining
		default:
			break;
	}

	//If we have no memory access then print out the source register
	if(instruction->memory_access_type == NO_MEMORY_ACCESS){
		print_variable(fl, instruction->operands.x86.source_register1, mode);

	//Otherwise there won't be a source register and instead we'll have an addressing operation
	} else {
		print_x86_addressing_mode_expression(fl, instruction, mode);
	}

	//Needed comma
	fprintf(fl, ", ");

	//Now print our destination
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print a multiplication instruction, in all the forms it can take
 */
static inline void print_sse_multiplication_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//First we'll print out the appropriate variety of subtraction 
	switch(instruction->instruction_type){
		case MULSS:
			fprintf(fl, "mulss ");
			break;
		case MULSD:
			fprintf(fl, "mulsd ");
			break;
		//We'll never get here, just to stop the compiler from complaining
		default:
			break;
	}

	//We will either have a register source or a memmory movement source
	if(instruction->memory_access_type == NO_MEMORY_ACCESS){
		print_variable(fl, instruction->operands.x86.source_register1, mode);
	} else {
		print_x86_addressing_mode_expression(fl, instruction, mode);
	}

	//Needed comma
	fprintf(fl, ", ");

	//Now print our destination
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print a division instruction, in all the forms it can take
 */
static inline void print_sse_division_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//First we'll print out the appropriate variety of subtraction 
	switch(instruction->instruction_type){
		case DIVSS:
			fprintf(fl, "divss ");
			break;
		case DIVSD:
			fprintf(fl, "divsd ");
			break;
		//We'll never get here, just to stop the compiler from complaining
		default:
			break;
	}

	/**
	 * If we have no memory access then we're drawing from the first source register,
	 * otherwise we'll display using all of the addressing infrastructure
	 */
	if(instruction->memory_access_type == NO_MEMORY_ACCESS){
		print_variable(fl, instruction->operands.x86.source_register1, mode);
	} else {
		print_x86_addressing_mode_expression(fl, instruction, mode);
	}

	//Needed comma
	fprintf(fl, ", ");

	//Now print our destination
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print a lea instruction. This will also handle all the complexities around
 * complex addressing modes
 */
static void print_lea_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//We'll always print out the lea value and the destination first
	switch(instruction->instruction_type){
		case LEAQ:
			fprintf(fl, "leaq ");
			break;
		case LEAL:
			fprintf(fl, "leal ");
			break;
		case LEAW:
			fprintf(fl, "leaw ");
			break;
		default:
			break;
	}

	//Now we'll print out one of the various complex addressing modes
	print_x86_addressing_mode_expression(fl, instruction, mode);

	fprintf(fl, ", ");

	//Now we print out the destination
	print_variable(fl, instruction->operands.x86.destination_register, mode);

	fprintf(fl, "\n");
}


/**
 * Print a neg instruction
 */
static void print_neg_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case NEGQ:
			fprintf(fl, "negq ");
			break;
		case NEGL:
			fprintf(fl, "negl ");
			break;
		case NEGW:
			fprintf(fl, "negw ");
			break;
		case NEGB:
			fprintf(fl, "negb ");
			break;
		default:
			break;
	}

	/**
	 * Print out what we're negating
	 */
	print_variable(fl, instruction->operands.x86.source_register1, mode);

	/**
	 * And the implied destination that is should be the same LR/register as the source
	 */
	fprintf(fl, " /* Destination ");
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, " */ ");

	//And give it a newlinw and we're done
	fprintf(fl, "\n");
}


/**
 * Print a not instruction
 */
static void print_not_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case NOTQ:
			fprintf(fl, "notq ");
			break;
		case NOTL:
			fprintf(fl, "notl ");
			break;
		case NOTW:
			fprintf(fl, "notw ");
			break;
		case NOTB:
			fprintf(fl, "notb ");
			break;
		default:
			break;
	}

	//Now we'll print out the destination register
	print_variable(fl, instruction->operands.x86.destination_register, mode);

	//And give it a newlinw and we're done
	fprintf(fl, "\n");
}


/**
 * Print a gp cmp instruction. These instructions can have two registers or
 * one register and one immediate value
 */
static inline void print_general_purpose_cmp_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case CMPQ:
			fprintf(fl, "cmpq ");
			break;
		case CMPL:
			fprintf(fl, "cmpl ");
			break;
		case CMPW:
			fprintf(fl, "cmpw ");
			break;
		case CMPB:
			fprintf(fl, "cmpb ");
			break;
		default:
			break;
	}

	/**
	 * We can either see a regular CMP with no memory access or we can see one
	 * that has a load as the second operand
	 */
	if(instruction->memory_access_type == NO_MEMORY_ACCESS){
		if(instruction->operands.x86.source_immediate != NULL){
			print_immediate_value(fl, instruction->operands.x86.source_immediate);
		} else {
			print_variable(fl, instruction->operands.x86.source_register2, mode);
		}
	} else {
		print_x86_addressing_mode_expression(fl, instruction, mode);
	}

	fprintf(fl, ",");

	//Now we'll need the source register. This may never be null
	print_variable(fl, instruction->operands.x86.source_register1, mode);

	//And give it a newline and we're done
	fprintf(fl, "\n");
}


/**
 * Print an sse cmp instruction. These instructions can have two registers or
 * one register and one immediate value
 */
static inline void print_sse_cmp_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case COMISS:
			fprintf(fl, "comiss ");
			break;
		case UCOMISS:
			fprintf(fl, "ucomiss ");
			break;
		case COMISD:
			fprintf(fl, "comisd ");
			break;
		case UCOMISD:
			fprintf(fl, "ucomisd ");
			break;
		default:
			break;
	}

	/**
	 * We can either see a regular CMP with no memory access or we can see one
	 * that has a load as the second operand
	 */
	if(instruction->memory_access_type == NO_MEMORY_ACCESS){
		print_variable(fl, instruction->operands.x86.source_register2, mode);
	} else {
		print_x86_addressing_mode_expression(fl, instruction, mode);
	}

	fprintf(fl, ",");

	//Now we'll need the source register. This may never be null
	print_variable(fl, instruction->operands.x86.source_register1, mode);

	//And give it a newline and we're done
	fprintf(fl, "\n");
}


/**
 * Print the specialized CMPSS or CMPSD instructions along with their comparison
 * selectors for SSE. We will handle all of the comparions selector logic here
 *
 * These instructions go like cmpss <option_code>, source register, destination
 */
static inline void print_sse_scalar_cmp_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch (instruction->instruction_type){
		case CMPSS:
			fprintf(fl, "cmpss ");
			break;
		case CMPSD:
			fprintf(fl, "cmpsd ");
			break;
		default:
			printf("Fatal internal compiler error: unreachable path hit\n");
			exit(1);
	}

	//Depending on the operand, we print out the needed comparison code immediate value
	switch(instruction->op){
		case L_THAN:
			fprintf(fl, "$1, "); //CMPLT
			break;

		case L_THAN_OR_EQ:
			fprintf(fl, "$2, "); //CMPLE
			break;

		case G_THAN:
			fprintf(fl, "$6, "); //CMPNLE
			break;

		case G_THAN_OR_EQ:
			fprintf(fl, "$5, "); //CMPNLT
			break;

		case DOUBLE_EQUALS:
			fprintf(fl, "$0, "); //CMPEQ
			break;
		
		case NOT_EQUALS:
			fprintf(fl, "$4, "); //CMPNEQ
			break;

		default:
			printf("Fatal internal compiler error: unreachable path hit\n");
			exit(1);
	}

	/**
	 * We can either see a regular CMPSx with no memory access or we can see one
	 * that has a load as the second operand
	 */
	if(instruction->memory_access_type == NO_MEMORY_ACCESS){
		print_variable(fl, instruction->operands.x86.source_register1, mode);
	} else {
		print_x86_addressing_mode_expression(fl, instruction, mode);
	}

	fprintf(fl, ", ");

	//Finally the second source which also doubles as the destination
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print out a setX instruction
 */
static void print_set_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case SETE:
			fprintf(fl, "sete ");
			break;
		case SETNE:
			fprintf(fl, "setne ");
			break;
		case SETGE:
			fprintf(fl, "setge ");
			break;
		case SETLE:
			fprintf(fl, "setle ");
			break;
		case SETL:
			fprintf(fl, "setl ");
			break;
		case SETG:
			fprintf(fl, "setg ");
			break;
		case SETAE:
			fprintf(fl, "setae ");
			break;
		case SETA:
			fprintf(fl, "seta ");
			break;
		case SETP:
			fprintf(fl, "setp ");
			break;
		case SETNP:
			fprintf(fl, "setnp ");
			break;
		case SETBE:
			fprintf(fl, "setbe ");
			break;
		case SETB:
			fprintf(fl, "setb ");
			break;
		//We should never get here
		default:
			break;
	}

	//Now we'll print the destination register
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print out a standard test instruction
 */
static void print_test_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case TESTQ:
			fprintf(fl, "testq ");
			break;
		case TESTL:
			fprintf(fl, "testl ");
			break;
		case TESTW:
			fprintf(fl, "testw ");
			break;
		case TESTB:
			fprintf(fl, "testb ");
			break;
		default:
			break;
	}

	//Now we'll print out the source and source2 registers. Test instruction
	//has no destination
	print_variable(fl, instruction->operands.x86.source_register1, mode);
	fprintf(fl, ",");
	print_variable(fl, instruction->operands.x86.source_register2, mode);

	//And give it a newline
	fprintf(fl, "\n");
}


/**
 * Print out an arithmetic left shift instruction
 */
static void print_sal_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case SALQ:
			fprintf(fl, "salq ");
			break;
		case SALL:
			fprintf(fl, "sall ");
			break;
		case SALW:
			fprintf(fl, "salw ");
			break;
		case SALB:
			fprintf(fl, "salb ");
			break;
		default:
			break;
	}

	//Now we'll need the source immediate/source
	if(instruction->operands.x86.source_register1 != NULL){
		print_variable(fl, instruction->operands.x86.source_register1, mode);
	} else {
		print_immediate_value(fl, instruction->operands.x86.source_immediate);
	}

	//Now our comma and the destination
	fprintf(fl, ",");
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print out a logical left shift instruction
 */
static void print_shl_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case SHLQ:
			fprintf(fl, "shlq ");
			break;
		case SHLL:
			fprintf(fl, "shll ");
			break;
		case SHLW:
			fprintf(fl, "shlw ");
			break;
		case SHLB:
			fprintf(fl, "shlb ");
			break;
		default:
			break;
	}

	//Now we'll need the source immediate/source
	if(instruction->operands.x86.source_register1 != NULL){
		print_variable(fl, instruction->operands.x86.source_register1, mode);
	} else {
		print_immediate_value(fl, instruction->operands.x86.source_immediate);
	}

	//Now our comma and the destination
	fprintf(fl, ",");
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print out an arithmetic right shift instruction
 */
static void print_sar_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case SARQ:
			fprintf(fl, "sarq ");
			break;
		case SARL:
			fprintf(fl, "sarl ");
			break;
		case SARW:
			fprintf(fl, "sarw ");
			break;
		case SARB:
			fprintf(fl, "sarb ");
			break;
		default:
			break;
	}

	//Now we'll need the source immediate/source
	if(instruction->operands.x86.source_register1 != NULL){
		print_variable(fl, instruction->operands.x86.source_register1, mode);
	} else {
		print_immediate_value(fl, instruction->operands.x86.source_immediate);
	}

	//Now our comma and the destination
	fprintf(fl, ",");
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print out a logical right shift instruction
 */
static void print_shr_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case SHRQ:
			fprintf(fl, "shrq ");
			break;
		case SHRL:
			fprintf(fl, "shrl ");
			break;
		case SHRW:
			fprintf(fl, "shrw ");
			break;
		case SHRB:
			fprintf(fl, "shrb ");
			break;
		default:
			break;
	}

	//Now we'll need the source immediate/source
	if(instruction->operands.x86.source_register1 != NULL){
		print_variable(fl, instruction->operands.x86.source_register1, mode);
	} else {
		print_immediate_value(fl, instruction->operands.x86.source_immediate);
	}

	//Now our comma and the destination
	fprintf(fl, ",");
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print out a bitwise AND instruction
 */
static void print_and_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case ANDQ:
			fprintf(fl, "andq ");
			break;
		case ANDL:
			fprintf(fl, "andl ");
			break;
		case ANDW:
			fprintf(fl, "andw ");
			break;
		case ANDB:
			fprintf(fl, "andb ");
			break;
		default:
			break;
	}

	/**
	 * If we have no memory access then we will go to register/constant printing. However
	 * if we do have memory access, we'll print out the addressing mode operation
	 */
	if(instruction->memory_access_type == NO_MEMORY_ACCESS){
		if(instruction->operands.x86.source_register1 != NULL){
			print_variable(fl, instruction->operands.x86.source_register1, mode);
		} else {
			print_immediate_value(fl, instruction->operands.x86.source_immediate);
		}

	} else {
		print_x86_addressing_mode_expression(fl, instruction, mode);
	}

	//Now our comma and the destination
	fprintf(fl, ",");
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print out a bitwise OR instruction
 */
static void print_or_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case ORQ:
			fprintf(fl, "orq ");
			break;
		case ORL:
			fprintf(fl, "orl ");
			break;
		case ORW:
			fprintf(fl, "orw ");
			break;
		case ORB:
			fprintf(fl, "orb ");
			break;
		default:
			break;
	}

	/**
	 * If we have no memory access then we will go to register/constant printing. However
	 * if we do have memory access, we'll print out the addressing mode operation
	 */
	if(instruction->memory_access_type == NO_MEMORY_ACCESS){
		if(instruction->operands.x86.source_register1 != NULL){
			print_variable(fl, instruction->operands.x86.source_register1, mode);
		} else {
			print_immediate_value(fl, instruction->operands.x86.source_immediate);
		}

	} else {
		print_x86_addressing_mode_expression(fl, instruction, mode);
	}

	//Now our comma and the destination
	fprintf(fl, ",");
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}


/**
 * Print out a bitwise XOR instruction
 */
static inline void print_xor_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	switch(instruction->instruction_type){
		case XORQ:
			fprintf(fl, "xorq ");
			break;
		case XORL:
			fprintf(fl, "xorl ");
			break;
		case XORW:
			fprintf(fl, "xorw ");
			break;
		case XORB:
			fprintf(fl, "xorb ");
			break;
		case XORPS:
			fprintf(fl, "xorps ");
			break;
		case XORPD:
			fprintf(fl, "xorpd ");
			break;
		default:
			break;
	}

	/**
	 * If we have no memory access then we will go to register/constant printing. However
	 * if we do have memory access, we'll print out the addressing mode operation
	 */
	if(instruction->memory_access_type == NO_MEMORY_ACCESS){
		if(instruction->operands.x86.source_register1 != NULL){
			print_variable(fl, instruction->operands.x86.source_register1, mode);
		} else {
			print_immediate_value(fl, instruction->operands.x86.source_immediate);
		}

	} else {
		print_x86_addressing_mode_expression(fl, instruction, mode);
	}

	//Now our comma and the destination
	fprintf(fl, ",");
	print_variable(fl, instruction->operands.x86.destination_register, mode);
	fprintf(fl, "\n");
}



/**
 * Print an instruction that has not yet been given registers
 */
void print_instruction(FILE* fl, instruction_t* instruction, variable_printing_mode_t mode){
	//This will be null often, but if we need it it'll be here
	basic_block_t* jumping_to_block = instruction->branch_info.if_block;

	switch (instruction->instruction_type) {
		case RET: {
			//Either/or may be NULL
			three_addr_var_t* rax_var = instruction->operands.x86.source_register1;
			three_addr_var_t* rdx_var = instruction->operands.x86.source_register2;

			//We always see the ret
			fprintf(fl, "ret");

			//If they're both NULL then we're done
			if(rax_var == NULL && rdx_var == NULL){
				fprintf(fl, "\n");
				break;
			}

			//Otherwise we need to see the opening comment
			fprintf(fl, " /* --> ");

			//Print the return if need be
			if(rax_var != NULL){
				print_variable(fl, rax_var, mode);
			}

			//And the raise
			if(rdx_var != NULL){
				//Comma separate so it looks nice
				if(rax_var != NULL){
					fprintf(fl, ", ");
				}

				fprintf(fl, "raise error ");
				print_variable(fl, rdx_var, mode);
			}

			//Finally the closing comment
			fprintf(fl, " */\n");
			break;
		}

		case NOP:
			fprintf(fl, "nop\n");
			break;
		case CQTO:
		case CLTD:
		case CWTL:
		case CBTW:
			print_conversion_instruction(fl, instruction, mode);
			break;
		case JMP:
			fprintf(fl, "jmp .L%d\n", jumping_to_block->block_id);
			break;
		case JE:
			fprintf(fl, "je .L%d\n", jumping_to_block->block_id);
			break;
		case JNE:
			fprintf(fl, "jne .L%d\n", jumping_to_block->block_id);
			break;
		case JZ:
			fprintf(fl, "jz .L%d\n", jumping_to_block->block_id);
			break;
		case JNZ:
			fprintf(fl, "jnz .L%d\n", jumping_to_block->block_id);
			break;
		case JG:
			fprintf(fl, "jg .L%d\n", jumping_to_block->block_id);
			break;
		case JL:
			fprintf(fl, "jl .L%d\n", jumping_to_block->block_id);
			break;
		case JGE:
			fprintf(fl, "jge .L%d\n", jumping_to_block->block_id);
			break;
		case JLE:
			fprintf(fl, "jle .L%d\n", jumping_to_block->block_id);
			break;
		case JA:
			fprintf(fl, "ja .L%d\n", jumping_to_block->block_id);
			break;
		case JB:
			fprintf(fl, "jb .L%d\n", jumping_to_block->block_id);
			break;
		case JAE:
			fprintf(fl, "jae .L%d\n", jumping_to_block->block_id);
			break;
		case JBE:
			fprintf(fl, "jbe .L%d\n", jumping_to_block->block_id);
			break;
		case JP:
			fprintf(fl, "jp .L%d\n", jumping_to_block->block_id);
			break;
		case ASM_INLINE:
			fprintf(fl, "%s\n", instruction->optional_storage.inlined_assembly.string);
			break;
		case SYSTEM_CALL:
			fprintf(fl, "syscall");

			if(instruction->operands.x86.destination_register != NULL){
				fprintf(fl, " /* --> ");
				print_variable(fl, instruction->operands.x86.destination_register, mode);
				fprintf(fl, " */\n");
			} else {
				fprintf(fl, " /* --> void */\n");
			}

			break;

		case CALL:
			fprintf(fl, "call %s", instruction->call_storage.called_function->func_name.string);

			//This could be NULL
			if(instruction->operands.x86.destination_register != NULL){
				fprintf(fl, " /* --> ");
				print_variable(fl, instruction->operands.x86.destination_register, mode);
				
				//Print out the error destination
				if(instruction->operands.x86.destination_register2 != NULL){
					fprintf(fl, ", ");
					print_variable(fl, instruction->operands.x86.destination_register2, mode);
				}

				fprintf(fl, " */");

			} else {
				fprintf(fl, " /* --> void");

				//Print out the error destination
				if(instruction->operands.x86.destination_register2 != NULL){
					fprintf(fl, ", ");
					print_variable(fl, instruction->operands.x86.destination_register2, mode);
				}

				fprintf(fl, " */");
			}

			//Final newline
			fprintf(fl, "\n");
			break;
		case INDIRECT_CALL:
			//Indirect function calls store the location of the call in op1
			fprintf(fl, "call *");
			print_variable(fl, instruction->operands.x86.source_register1, mode);

			//This could be NULL
			if(instruction->operands.x86.destination_register != NULL){
				fprintf(fl, " /* --> ");
				print_variable(fl, instruction->operands.x86.destination_register, mode);
				
				//Print out the error destination
				if(instruction->operands.x86.destination_register2 != NULL){
					fprintf(fl, ", ");
					print_variable(fl, instruction->operands.x86.destination_register2, mode);
				}

				fprintf(fl, " */");

			} else {
				fprintf(fl, " /* --> void");

				//Print out the error destination
				if(instruction->operands.x86.destination_register2 != NULL){
					fprintf(fl, ", ");
					print_variable(fl, instruction->operands.x86.destination_register2, mode);
				}

				fprintf(fl, " */");
			}

			//Final newline
			fprintf(fl, "\n");
			break;

		case PUSH:
			fprintf(fl, "push ");
			print_variable(fl, instruction->operands.x86.source_register1, mode);
			fprintf(fl, "\n");
			break;

		case PUSH_DIRECT_GP:
			fprintf(fl, "push ");
			//We have to print a register here, there's no choice
			print_64_bit_register_name(fl, instruction->push_or_pop_reg.gen_purpose);
			fprintf(fl, "\n");
			break;

		case PUSH_DIRECT_SSE:
			fprintf(fl, "push ");
			//We have to print a register here, there's no choice
			print_double_precision_sse_register(fl, instruction->push_or_pop_reg.sse_register);
			fprintf(fl, "\n");
			break;

		case POP:
			fprintf(fl, "pop ");
			print_variable(fl, instruction->operands.x86.source_register1, mode);
			fprintf(fl, "\n");
			break;

		case POP_DIRECT_GP:
			fprintf(fl, "pop ");
			//We have to print a register here, there's no choice
			print_64_bit_register_name(fl, instruction->push_or_pop_reg.gen_purpose);
			fprintf(fl, "\n");
			break;

		case POP_DIRECT_SSE:
			fprintf(fl, "pop ");
			//We have to print a register here, there's no choice
			print_double_precision_sse_register(fl, instruction->push_or_pop_reg.sse_register);
			fprintf(fl, "\n");
			break;

		case INCL:
		case INCQ:
		case INCW:
		case INCB:
			print_inc_instruction(fl, instruction, mode);
			break;

		case DECL:
		case DECQ:
		case DECW:
		case DECB:
			print_dec_instruction(fl, instruction, mode);
			break;

		case MULW:
		case MULB:
		case MULL:
		case MULQ:
			print_unsigned_multiplication_instruction(fl, instruction, mode);
			break;

		case IMULW:
		case IMULB:
		case IMULQ:
		case IMULL:
			print_signed_multiplication_instruction(fl, instruction, mode);
			break;

		case DIVB:
		case DIVW:
		case DIVL:
		case DIVQ:
		case IDIVB:
		case IDIVW:
		case IDIVL:
		case IDIVQ:
			print_division_instruction(fl, instruction, mode);
			break;

		//Handle addition instructions
		case ADDB:
		case ADDW:
		case ADDL:
		case ADDQ:
			print_addition_instruction(fl, instruction, mode);
			break;

		//Handle subtraction instruction
		case SUBB:
		case SUBW:
		case SUBL:
		case SUBQ:
			print_subtraction_instruction(fl, instruction, mode);
			break;

		//Handle movement instructions
		case MOVB:
		case MOVW:
		case MOVL:
		case MOVQ:
		case MOVD:
		case MOVDQU:
		case MOVDQA:
		case MOVSBW:
		case MOVSBL:
		case MOVSBQ:
		case MOVSWL:
		case MOVSWQ:
		case MOVSLQ:
		case MOVZBW:
		case MOVZBL:
		case MOVZBQ:
		case MOVZWL:
		case MOVZWQ:
		case CMOVEW:
		case CMOVEL:
		case CMOVEQ:
		case CMOVNEW:
		case CMOVNEL:
		case CMOVNEQ:
		case CMOVGW:
		case CMOVGL:
		case CMOVGQ:
		case CMOVLW:
		case CMOVLL:
		case CMOVLQ:
		case CMOVGEW:
		case CMOVGEL:
		case CMOVGEQ:
		case CMOVLEW:
		case CMOVLEL:
		case CMOVLEQ:
		case CMOVZW:
		case CMOVZL:
		case CMOVZQ:
		case CMOVNZW:
		case CMOVNZL:
		case CMOVNZQ:
		case CMOVAW:
		case CMOVAL:
		case CMOVAQ:
		case CMOVAEW:
		case CMOVAEL:
		case CMOVAEQ:
		case CMOVBW:
		case CMOVBL:
		case CMOVBQ:
		case CMOVBEW:
		case CMOVBEL:
		case CMOVBEQ:
		case CMOVNPW:
		case CMOVNPL:
		case CMOVNPQ:
		case CMOVPW:
		case CMOVPL:
		case CMOVPQ:
			/**
			 * Now we go based on what kind of memory
			 * access we're doing here. This will determine
			 * the final output of our move
			 */
			switch(instruction->memory_access_type){
				case NO_MEMORY_ACCESS:
					print_general_purpose_register_to_register_move(fl, instruction, mode);
					break;

				case WRITE_TO_MEMORY:
					print_general_purpose_register_to_memory_move(fl, instruction, mode);
					break;

				case READ_FROM_MEMORY:
					print_general_purpose_memory_to_register_move(fl, instruction, mode);
					break;
			}

			break;

		//Handle lea printing
		case LEAW:
		case LEAL:
		case LEAQ:
			//Invoke the helper
			print_lea_instruction(fl, instruction, mode);
			break;

		//Handle neg printing
		case NEGB:
		case NEGW:
		case NEGL:
		case NEGQ:
			print_neg_instruction(fl, instruction, mode);
			break;

		//Handle not(one's complement) printing
		case NOTB:
		case NOTW:
		case NOTL:
		case NOTQ:
			print_not_instruction(fl, instruction, mode);
			break;

		//Handle our CMP instructions
		case CMPB:
		case CMPW:
		case CMPL:
		case CMPQ:
			print_general_purpose_cmp_instruction(fl, instruction, mode);
			break;
		
		case CMPSS:
		case CMPSD:
			print_sse_scalar_cmp_instruction(fl, instruction, mode);
			break;

		case UCOMISD:
		case UCOMISS:
		case COMISS:
		case COMISD:
			print_sse_cmp_instruction(fl, instruction, mode);
			break;

		//Handle a simple sete instruction
		case SETE:
		case SETNE:
		case SETGE:
		case SETLE:
		case SETL:
		case SETG:
		case SETAE:
		case SETA:
		case SETBE:
		case SETB:
		case SETNP:
		case SETP:
			print_set_instruction(fl, instruction, mode);
			break;
		
		//Handle a test instruction
		case TESTB:
		case TESTL:
		case TESTW:
		case TESTQ:
			print_test_instruction(fl, instruction, mode);
			break;

		//Handle an arithmetic left shift instruction
		case SALB:
		case SALW:
		case SALL:
		case SALQ:
			print_sal_instruction(fl, instruction, mode);
			break;

		//Handle a logical left shift instruction
		case SHLB:
		case SHLW:
		case SHLL:
		case SHLQ:
			print_shl_instruction(fl, instruction, mode);
			break;

		//Handle a logical right shift instruction
		case SHRB:
		case SHRW:
		case SHRL:
		case SHRQ:
			print_shr_instruction(fl, instruction, mode);
			break;

		//Handle an arithmentic right shift instruction
		case SARW:
		case SARB:
		case SARL:
		case SARQ:
			print_sar_instruction(fl, instruction, mode);
			break;

		//Handle a bitwise and instruction
		case ANDL:
		case ANDQ:
		case ANDB:
		case ANDW:
			print_and_instruction(fl, instruction, mode);
			break;

		//Handle a bitwise inclusive or instruction
		case ORB:
		case ORW:
		case ORL:
		case ORQ:
			print_or_instruction(fl, instruction, mode);
			break;

		//Handle a bitwise exclusive or instruction
		case XORB:
		case XORW:
		case XORL:
		case XORQ:
		case XORPS:
		case XORPD:
			print_xor_instruction(fl, instruction, mode);
			break;

		//Handle the very rare case of an indirect jump. This will only appear in switch/raise statements
		case INDIRECT_JMP:
			//The star makes this indirect
			fprintf(fl, "jmp *");

			//Grab this out for convenience
			jump_table_t* jumping_to_block = instruction->branch_info.if_block;

			//We first print out the jumping to block
			fprintf(fl, ".JT%d(,", jumping_to_block->jump_table_id);

			//Now we print out the address register(in 2);
			print_variable(fl, instruction->operands.x86.address_register2, mode);

			//And then a comma and the multplicator
			fprintf(fl, ",%ld)\n", instruction->operands.x86.address_multiplier);

			break;

		/**
		 * PHI functions are printed in the exact same manner they are for instructions. These
		 * will be dealt with after we perform register allocation
		 */
		case PHI_FUNCTION:
			//Print it in block header mode
			print_variable(fl, instruction->operands.oir.assignee, PRINTING_VAR_BLOCK_HEADER);
			fprintf(fl, " <- PHI");
			print_phi_parameter_array(fl, &(instruction->parameters.phi_parameters), PRINTING_VAR_BLOCK_HEADER);
			fprintf(fl, "\n");
			break;

		/**
		 * ============================ Begin floating point area ==============================
		 * The instructions below operate either exclusively with xmm registers or with a mix
		 * of xmm and general purpose registers or memory operations. These handle basic movement
		 * and conversion
		 */
		case MOVAPD:
		case MOVAPS:
		case MOVUPS:
		case MOVSD:
		case MOVSS:
		case CVTTSS2SIL:
		case CVTTSS2SIQ:
		case CVTTSD2SIL:
		case CVTTSD2SIQ:
		case CVTSD2SS:
		case CVTSS2SD:
		case CVTSI2SSL:
		case CVTSI2SSQ:
		case CVTSI2SDL:
		case CVTSI2SDQ:
			/**
			 * Now we go based on what kind of memory
			 * access we're doing here. This will determine
			 * the final output of our move
			 */
			switch(instruction->memory_access_type){
				case NO_MEMORY_ACCESS:
					print_sse_register_to_register_move(fl, instruction, mode);
					break;

				case WRITE_TO_MEMORY:
					print_sse_register_to_memory_move(fl, instruction, mode);
					break;

				case READ_FROM_MEMORY:
					print_sse_memory_to_register_move(fl, instruction, mode);
					break;
			}

			break;

		case ADDSS:
		case ADDSD:
			print_sse_addition_instruction(fl, instruction, mode);
			break;

		case SUBSS:
		case SUBSD:
			print_sse_subtraction_instruction(fl, instruction, mode);
			break;

		case MULSS:
		case MULSD:
			print_sse_multiplication_instruction(fl, instruction, mode);
			break;

		case DIVSS:
		case DIVSD:
			print_sse_division_instruction(fl, instruction, mode);
			break;

		case PAND:
			fprintf(fl, "pand ");
			print_variable(fl, instruction->operands.x86.source_register1, mode);
			fprintf(fl, ", ");
			print_variable(fl, instruction->operands.x86.destination_register, mode);
			fprintf(fl, "\n");

			break;

		case PANDN:
			fprintf(fl, "pandn ");
			print_variable(fl, instruction->operands.x86.source_register1, mode);
			fprintf(fl, ", ");
			print_variable(fl, instruction->operands.x86.destination_register, mode);
			fprintf(fl, "\n");

			break;

		case POR:
			fprintf(fl, "por ");
			print_variable(fl, instruction->operands.x86.source_register1, mode);
			fprintf(fl, ", ");
			print_variable(fl, instruction->operands.x86.destination_register, mode);
			fprintf(fl, "\n");

			break;
		
		//Generic PXOR
		case PXOR:
			fprintf(fl, "pxor ");
			print_variable(fl, instruction->operands.x86.source_register1, mode);
			fprintf(fl, ", ");
			print_variable(fl, instruction->operands.x86.destination_register, mode);
			fprintf(fl, "\n");

			break;
		
		//PXOR instruction that is used for the express purpose of wiping out a register,
		//and nothing more
		case PXOR_CLEAR:
			fprintf(fl, "pxor ");
			print_variable(fl, instruction->operands.x86.destination_register, mode);
			fprintf(fl, ", ");
			print_variable(fl, instruction->operands.x86.destination_register, mode);
			fprintf(fl, "\n");

			break;

		//XORQ is similar to PXOR_CLEAR in that we exclusively use it to
		//wipe out register values
		case XORQ_CLEAR:
			fprintf(fl, "xorq ");
			print_variable(fl, instruction->operands.x86.destination_register, mode);
			fprintf(fl, ", ");
			print_variable(fl, instruction->operands.x86.destination_register, mode);
			fprintf(fl, "\n");

			break;

		case XORL_CLEAR:
			fprintf(fl, "xorl ");
			print_variable(fl, instruction->operands.x86.destination_register, mode);
			fprintf(fl, ", ");
			print_variable(fl, instruction->operands.x86.destination_register, mode);
			fprintf(fl, "\n");

			break;

		case XORW_CLEAR:
			fprintf(fl, "xorw ");
			print_variable(fl, instruction->operands.x86.destination_register, mode);
			fprintf(fl, ", ");
			print_variable(fl, instruction->operands.x86.destination_register, mode);
			fprintf(fl, "\n");

			break;

		case XORB_CLEAR:
			fprintf(fl, "xorb ");
			print_variable(fl, instruction->operands.x86.destination_register, mode);
			fprintf(fl, ", ");
			print_variable(fl, instruction->operands.x86.destination_register, mode);
			fprintf(fl, "\n");

			break;

		//Show a default error message. This is for the Dev's use only
		default:
			fprintf(fl, "Not yet selected. Statement code is: %d\n", instruction->statement_type);
			break;
	}
}


/**
 * Emit a decrement instruction
 */
instruction_t* emit_dec_instruction(three_addr_var_t* decrementee, u_int32_t line_number){
	//First allocate it
	instruction_t* dec_stmt = calloc(1, sizeof(instruction_t));

	//Now we populate
	dec_stmt->statement_type = THREE_ADDR_CODE_DEC_STMT;

	/**
	 * If this is not a temporary variable, then we'll
	 * emit an exact copy and let the SSA system handle it
	 */
	if(decrementee->variable_type != VARIABLE_TYPE_TEMP){
		dec_stmt->operands.oir.assignee = emit_var_copy(decrementee);

	//Otherwise, we'll need to spawn a new temporary variable
	} else {
		dec_stmt->operands.oir.assignee = emit_temp_var(decrementee->type);
	}

	//This is always our input variable
	dec_stmt->operands.oir.operand1 = decrementee;

	//And give it back
	dec_stmt->line_number = line_number;
	return dec_stmt;
}


/**
 * Emit an increment instruction
 */
instruction_t* emit_inc_instruction(three_addr_var_t* incrementee, u_int32_t line_number){
	//First allocate it
	instruction_t* inc_stmt = calloc(1, sizeof(instruction_t));

	//Now we populate
	inc_stmt->statement_type = THREE_ADDR_CODE_INC_STMT;

	/**
	 * If this is not a temporary variable, then we'll
	 * emit an exact copy and let the SSA system handle it
	 */
	if(incrementee->variable_type != VARIABLE_TYPE_TEMP){
		inc_stmt->operands.oir.assignee = emit_var_copy(incrementee);

	//Otherwise, we'll need to spawn a new temporary variable
	} else {
		inc_stmt->operands.oir.assignee = emit_temp_var(incrementee->type);
	}

	//No matter what this is the op1
	inc_stmt->operands.oir.operand1 = incrementee;

	//And give it back
	inc_stmt->line_number = line_number;
	return inc_stmt;
}


/**
 * Create and return a constant three address var
 */
three_addr_const_t* emit_constant(generic_ast_node_t* const_node){
	//First we'll dynamically allocate the constant
	three_addr_const_t* constant = calloc(1, sizeof(three_addr_const_t));

	//Now we'll assign the appropriate values
	constant->const_type = const_node->constant_type; 
	constant->type = const_node->inferred_type;

	//Now based on what type we have we'll make assignments
	switch(constant->const_type){
		case CHAR_CONST:
			constant->constant_value.char_constant = const_node->constant_value.char_value;
			break;
		case BYTE_CONST:
			constant->constant_value.signed_byte_constant = const_node->constant_value.signed_byte_value;
			break;
		case BYTE_CONST_FORCE_U:
			constant->constant_value.unsigned_byte_constant = const_node->constant_value.unsigned_byte_value;
			break;
		case SHORT_CONST:
			constant->constant_value.signed_short_constant = const_node->constant_value.signed_short_value;
			break;
		case SHORT_CONST_FORCE_U:
			constant->constant_value.unsigned_short_constant = const_node->constant_value.unsigned_short_value;
			break;
		case INT_CONST:
			constant->constant_value.signed_integer_constant = const_node->constant_value.signed_int_value;
			break;
		case INT_CONST_FORCE_U:
			constant->constant_value.unsigned_integer_constant = const_node->constant_value.unsigned_int_value;
			break;
		case LONG_CONST:
			constant->constant_value.signed_long_constant = const_node->constant_value.signed_long_value;
			break;
		case LONG_CONST_FORCE_U:
			constant->constant_value.unsigned_long_constant = const_node->constant_value.unsigned_long_value;
			break;
		//These need to be emitted via the local constant(.LC) system, so any attempt to call this from here is
		//an error
		case DOUBLE_CONST:
		case FLOAT_CONST:
		case STR_CONST:
		case FUNC_CONST:
		case STACK_PASSED_PARAM_OFFSET:
			printf("Fatal internal compiler error: string, function pointer, f32 and f64 constants may not be emitted directly\n");
			exit(1);
		//Some very weird error here
		default:
			printf("Fatal internal compiler error: unrecognizable constant type found in constant\n");
			exit(1);
	}
	
	//Once all that is done, we can leave
	return constant;
}


/**
 * Emit a stack passed parameter offset constant
 */
three_addr_const_t* emit_stack_passed_parameter_offset_constant(stack_region_t* region, generic_type_t* type) {
	//First we'll dynamically allocate the constant
	three_addr_const_t* constant = calloc(1, sizeof(three_addr_const_t));

	//This is a special kind of constant
	constant->const_type = STACK_PASSED_PARAM_OFFSET;

	//Store the type as well
	constant->type = type;

	//And the region
	constant->constant_value.parameter_passed_stack_region = region;

	//Give this back
	return constant;
}


/**
 * Emit a return statement. The returnee variable may or may not be null
 */
instruction_t* emit_ret_instruction(three_addr_var_t* returnee, u_int32_t line_number){
	//First allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Let's now populate it appropriately
	stmt->statement_type = THREE_ADDR_CODE_RET_STMT;
	//Set op1 to be the returnee
	stmt->operands.oir.operand1 = returnee;

	//And that's all, so we'll hop out
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a raise statement. Unlike a ret statement we are guaranteed to have an op1 here
 * because we must always be raising an error
 */
instruction_t* emit_raise_instruction(three_addr_var_t* raised_error, u_int32_t line_number){
	//First we allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Now we populate
	stmt->statement_type = THREE_ADDR_CODE_RAISE_STMT;
	stmt->operands.oir.operand1 = raised_error;

	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a binary operator three address code statement. Once we're here, we expect that the caller has created and 
 * supplied the appropriate variables
 */
instruction_t* emit_binary_operation_instruction(three_addr_var_t* assignee, three_addr_var_t* op1, ollie_token_t op, three_addr_var_t* op2, u_int32_t line_number){
	//First allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Let's now populate it with the appropriate values
	stmt->statement_type = THREE_ADDR_CODE_BIN_OP_STMT;
	stmt->operands.oir.assignee = assignee;
	stmt->operands.oir.operand1 = op1;
	stmt->op = op;
	stmt->operands.oir.operand2 = op2;

	//Give back the newly allocated statement
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a binary operation with a constant three address code statement
 */
instruction_t* emit_binary_operation_with_const_instruction(three_addr_var_t* assignee, three_addr_var_t* op1, ollie_token_t op, three_addr_const_t* op2, u_int32_t line_number){
	//First allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Let's now populate it with the appropriate values
	stmt->statement_type = THREE_ADDR_CODE_BIN_OP_WITH_CONST_STMT;
	stmt->operands.oir.assignee = assignee;
	stmt->operands.oir.operand1 = op1;
	stmt->op = op;
	stmt->operands.oir.constant_operand = op2;

	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a three address initializer expression
 *
 * NOTE: the destination is in the first address operand
 */
instruction_t* emit_initialization_instruction(three_addr_var_t* being_initialized, three_addr_initializer_t* initializer, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	stmt->statement_type = THREE_ADDR_CODE_INITIALIZER_STMT;
	stmt->operands.oir.initializer_operand = initializer;

	/**
	 * Initialization instructions only ever have a destination address expression
	 */
	stmt->operands.oir.destination_address_expression = (addressing_operands_t){being_initialized, NULL, NULL, 0, NULL, ADDRESSING_MODE_BASE_ADDRESS_ONLY};
	stmt->memory_access_type = WRITE_TO_MEMORY;

	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit an assignment three address code statement. Once we're here, we expect that the caller has created and supplied the
 * appropriate variables
 */
instruction_t* emit_assignment_instruction(three_addr_var_t* assignee, three_addr_var_t* op1, u_int32_t line_number){
	//First allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Define the class
	stmt->statement_type = THREE_ADDR_CODE_ASSN_STMT;
	//Let's now populate it with values
	stmt->operands.oir.assignee = assignee;
	stmt->operands.oir.operand1 = op1;

	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a synthetic memory initialization statement. These will always be wiped away by the
 * optimizer
 */
instruction_t* emit_synthetic_memory_initialization(three_addr_var_t* memory_address_var, u_int32_t line_number){
	//First allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	stmt->statement_type = THREE_ADDR_CODE_MEMORY_REGION_INITIALIZATION;
	stmt->operands.oir.assignee = memory_address_var;

	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a statement that only uses two vars of the form var1 <- var2
 *
 * This truncating assignment instruction is designed specifically and only
 * for the truncating cast AST node type
 *
 * NOTE: there is no such thing as a constant assignment truncating assignment
 * expression. The RHS will always be a variable
 */
instruction_t* emit_truncating_assignment_instruction(three_addr_var_t* assignee, three_addr_var_t* op1, u_int32_t line_number){
	//First allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Define the class
	stmt->statement_type = THREE_ADDR_CODE_TRUNCATING_ASSN_STMT;

	//Let's now populate it with values
	stmt->operands.oir.assignee = assignee;
	stmt->operands.oir.operand1 = op1;

	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a memory copy statement from one memory region to another. This exists
 * purely as an OIR statement and is converted to moves later on down the road
 */
instruction_t* emit_memory_copy_instruction(addressing_operands_t* destination_address, addressing_operands_t* source_address, u_int64_t byte_amount_to_copy, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Flag as a memory copy statement
	stmt->statement_type = THREE_ADDR_CODE_MEMORY_COPY_STATEMENT;

	//Flag that this is a write to memory and store how much we need to copy
	stmt->memory_access_type = WRITE_TO_MEMORY;
	stmt->optional_storage.byte_amount_to_copy = byte_amount_to_copy;
	
	/**
	 * The destination and source are always represented as addressing
	 * mode expressions
	 */
	stmt->operands.oir.destination_address_expression = *destination_address;
	stmt->operands.oir.source_address_expression = *source_address;

	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a memory copy statement from one memory region to another. This exists
 * purely as an OIR statement and is converted to moves later on down the road
 *
 * This variation is meant for the most common use case where the destination is
 * just a base address
 */
instruction_t* emit_memory_copy_instruction_base_address_only(three_addr_var_t* destination_address, three_addr_var_t* source_address, u_int64_t byte_amount_to_copy, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Flag as a memory copy statement
	stmt->statement_type = THREE_ADDR_CODE_MEMORY_COPY_STATEMENT;

	//Flag that this is a write to memory and store how much we need to copy
	stmt->memory_access_type = WRITE_TO_MEMORY;
	stmt->optional_storage.byte_amount_to_copy = byte_amount_to_copy;

	/**
	 * The source and destination address expression in this instance are both just BASE_ADDRESS_ONLY
	 */
	stmt->operands.oir.destination_address_expression = (addressing_operands_t){destination_address, NULL, NULL, 0, NULL, ADDRESSING_MODE_BASE_ADDRESS_ONLY};
	stmt->operands.oir.source_address_expression = (addressing_operands_t){source_address, NULL, NULL, 0, NULL, ADDRESSING_MODE_BASE_ADDRESS_ONLY};

	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a load statement directly. This should only be used during spilling
 */
instruction_t* emit_load_instruction(three_addr_var_t* assignee, three_addr_var_t* stack_pointer, type_symtab_t* symtab, u_int64_t offset, u_int32_t line_number){
	//Allocate the instruction
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Select the size
	variable_size_t size = get_type_size(assignee->type);

	//Select the appropriate register
	switch(size){
		case BYTE:
			stmt->instruction_type = MOVB;
			break;
		case WORD:
			stmt->instruction_type = MOVW;
			break;
		case DOUBLE_WORD:
			stmt->instruction_type = MOVL;
			break;
		case QUAD_WORD:
			stmt->instruction_type = MOVQ;
			break;
		case SINGLE_PRECISION:
			stmt->instruction_type = MOVSS;
			break;
		case DOUBLE_PRECISION:
			stmt->instruction_type = MOVSD;
			break;
		default:
			break;
	}

	stmt->operands.x86.destination_register = assignee;
	//Stack pointer is source 1
	stmt->operands.x86.address_register1 = stack_pointer;
	stmt->operands.x86.addressing_mode = ADDRESSING_MODE_OFFSET_ONLY;
	//Loading is reading from memory
	stmt->memory_access_type = READ_FROM_MEMORY;

	//Emit an integer constant for this offset
	stmt->operands.x86.address_offset = emit_direct_integer_or_char_constant(offset, lookup_type_name_only(symtab, "u64", NOT_MUTABLE)->type);

	//And we're done, we can return it
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a store statement directly. This should only be used during spilling in the register allocator
 */
instruction_t* emit_store_instruction(three_addr_var_t* source, three_addr_var_t* stack_pointer, type_symtab_t* symtab, u_int64_t offset, u_int32_t line_number){
	//Allocate the instruction
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Select the size
	variable_size_t size = get_type_size(source->type);

	//Select the appropriate register
	switch(size){
		case BYTE:
			stmt->instruction_type = MOVB;
			break;
		case WORD:
			stmt->instruction_type = MOVW;
			break;
		case DOUBLE_WORD:
			stmt->instruction_type = MOVL;
			break;
		case QUAD_WORD:
			stmt->instruction_type = MOVQ;
			break;
		case SINGLE_PRECISION:
			stmt->instruction_type = MOVSS;
			break;
		case DOUBLE_PRECISION:
			stmt->instruction_type = MOVSD;
			break;
		default:
			break;
	}

	//We'll have the stored variable as our source
	stmt->operands.x86.source_register1 = source;
	
	//Stack pointer our base address
	stmt->operands.x86.address_register1 = stack_pointer;
	stmt->operands.x86.addressing_mode = ADDRESSING_MODE_OFFSET_ONLY;
	//Storing is writing to memory
	stmt->memory_access_type = WRITE_TO_MEMORY;

	//Emit an integer constant for this offset
	stmt->operands.x86.address_offset = emit_direct_integer_or_char_constant(offset, lookup_type_name_only(symtab, "u64", NOT_MUTABLE)->type);

	//And we're done, we can return it
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit an assignment "three" address code statement
 */
instruction_t* emit_assignment_with_const_instruction(three_addr_var_t* assignee, three_addr_const_t* constant, u_int32_t line_number){
	//First allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Let's now populate it with values
	stmt->statement_type = THREE_ADDR_CODE_ASSN_CONST_STMT;
	stmt->operands.oir.assignee = assignee;
	stmt->operands.oir.constant_operand = constant;

	//And that's it, we'll now just give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a conditional movement statement. Unlike regular moves, we will also need to provide the conditional and branch type for this
 */
instruction_t* emit_conditional_movement_statement(three_addr_var_t* assignee, three_addr_var_t* if_assignee, three_addr_var_t* else_assignee, three_addr_var_t* conditional,
													conditional_movement_type_t movement_type, branch_category_t branch_category, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	stmt->statement_type = THREE_ADDR_CODE_CONDITIONAL_MOVEMENT_STMT;
	stmt->operands.oir.assignee = assignee;
	stmt->operands.oir.operand1 = if_assignee;
	stmt->operands.oir.operand2 = else_assignee;
	
	//The movement type informs how we assign over
	stmt->movement_type = movement_type;

	//This relies on the conditional to set codes
	stmt->relies_on = conditional;

	/**
	 * Due to the lowering requirements for floating point operations, we need to store
	 * whehter or not this is an inverse branch or a regular branch
	 */
	stmt->branch_info.branch_category = branch_category;

	//Flag that this value sets condition codes, and will not need a setX after it
	stmt->relies_on->sets_cc = TRUE;

	//Give back the statement
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a conditional movement statement with the else being a constant. Unlike regular moves, we will also need to provide the conditional and conditional movement type for this
 */
instruction_t* emit_conditional_movement_with_const_statement(three_addr_var_t* assignee, three_addr_var_t* if_assignee, three_addr_const_t* else_assignee, three_addr_var_t* conditional,
																conditional_movement_type_t movement_type, branch_category_t branch_category, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	stmt->statement_type = THREE_ADDR_CODE_CONDITIONAL_MOVEMENT_STMT;
	stmt->operands.oir.assignee = assignee;
	stmt->operands.oir.operand1 = if_assignee;
	stmt->operands.oir.constant_operand = else_assignee;
	
	//The movement type informs how we assign over
	stmt->movement_type = movement_type;

	//This relies on the conditional to set codes
	stmt->relies_on = conditional;

	/**
	 * Due to the lowering requirements for floating point operations, we need to store
	 * whehter or not this is an inverse branch or a regular branch
	 */
	stmt->branch_info.branch_category = branch_category;

	//Flag that this value sets condition codes, and will not need a setX after it
	stmt->relies_on->sets_cc = TRUE;

	//Give back the statement
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a store statement that only uses the base address
 */
instruction_t* emit_store_base_address_only(three_addr_var_t* base_address, three_addr_var_t* storee, generic_type_t* memory_write_type, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Package up the statement type and destination address expression
	stmt->statement_type = THREE_ADDR_CODE_STORE_STATEMENT;
	stmt->operands.oir.destination_address_expression = (addressing_operands_t){base_address, NULL, NULL, 0, NULL, ADDRESSING_MODE_BASE_ADDRESS_ONLY};

	//Important - add the type that we expect to be writing to in memory
	stmt->type_storage.memory_read_write_type = memory_write_type;

	//The storee goes inside of operand 1
	stmt->operands.oir.operand1 = storee;

	//And that's it, we'll now just give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a store statement that only uses the base address
 */
instruction_t* emit_constant_store_base_address_only(three_addr_var_t* base_address, three_addr_const_t* storee, generic_type_t* memory_write_type, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Package up the statement type and destination address expression
	stmt->statement_type = THREE_ADDR_CODE_STORE_STATEMENT;
	stmt->operands.oir.destination_address_expression = (addressing_operands_t){base_address, NULL, NULL, 0, NULL, ADDRESSING_MODE_BASE_ADDRESS_ONLY};

	//Important - add the type that we expect to be writing to in memory
	stmt->type_storage.memory_read_write_type = memory_write_type;

	//The storee goes inside of the constant slot
	stmt->operands.oir.constant_operand = storee;

	//And that's it, we'll now just give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a store with a base address and an index value(variable offset). This maps
 * to an addressing mode of REGISTERS_ONLY
 */
instruction_t* emit_store_base_address_and_index(three_addr_var_t* base_address, three_addr_var_t* index, three_addr_var_t* storee, generic_type_t* memory_write_type, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Package up the statement type and destination address expression
	stmt->statement_type = THREE_ADDR_CODE_STORE_STATEMENT;
	stmt->operands.oir.destination_address_expression = (addressing_operands_t){base_address, index, NULL, 0, NULL, ADDRESSING_MODE_REGISTERS_ONLY};

	//What we're storing
	stmt->operands.oir.operand1 = storee;

	//Important - add the type that we expect to be writing to in memory
	stmt->type_storage.memory_read_write_type = memory_write_type;

	//And give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a store with a base address and a constant offset value. This maps to 
 * an addressing mode of OFFSET_ONLY
 */
instruction_t* emit_store_base_address_and_constant_offset(three_addr_var_t* base_address, three_addr_const_t* offset, three_addr_var_t* storee, generic_type_t* memory_write_type, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Package up the statement type and destination address expression
	stmt->statement_type = THREE_ADDR_CODE_STORE_STATEMENT;
	stmt->operands.oir.destination_address_expression = (addressing_operands_t){base_address, NULL, offset, 0, NULL, ADDRESSING_MODE_OFFSET_ONLY};

	//What we're storing goes in op1
	stmt->operands.oir.operand1 = storee;

	//Important - add the type that we expect to be writing to in memory
	stmt->type_storage.memory_read_write_type = memory_write_type;

	//And give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a rip-relative store instruction. This maps to an addressing
 * mode of RIP_RELATIVE
 */
instruction_t* emit_store_rip_relative(three_addr_var_t* instruction_pointer, three_addr_var_t* rip_relative_variable, three_addr_var_t* storee, generic_type_t* memory_write_type, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Package up the statement type and destination address expression
	stmt->statement_type = THREE_ADDR_CODE_STORE_STATEMENT;
	stmt->operands.oir.destination_address_expression = (addressing_operands_t){instruction_pointer, NULL, NULL, 0, rip_relative_variable, ADDRESSING_MODE_RIP_RELATIVE};

	//What we're storing goes in op1
	stmt->operands.oir.operand1 = storee;

	//Important - add the type that we expect to be writing to in memory
	stmt->type_storage.memory_read_write_type = memory_write_type;

	//And give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a store with a base address and constant offset value. This specific
 * overload allows us to store a constant instead of a variable
 */
instruction_t* emit_constant_store_base_address_and_constant_offset(three_addr_var_t* base_address, three_addr_const_t* offset, three_addr_const_t* storee, generic_type_t* memory_write_type, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Package up the statement type and destination address expression
	stmt->statement_type = THREE_ADDR_CODE_STORE_STATEMENT;
	stmt->operands.oir.destination_address_expression = (addressing_operands_t){base_address, NULL,	offset, 0, NULL, ADDRESSING_MODE_RIP_RELATIVE};

	//What we're storing
	stmt->operands.oir.constant_operand = storee;

	//Important - add the type that we expect to be writing to in memory
	stmt->type_storage.memory_read_write_type = memory_write_type;

	//And give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a load instruction that only uses the base address
 */
instruction_t* emit_load_base_address_only(three_addr_var_t* assignee, three_addr_var_t* base_address, generic_type_t* memory_read_type, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Package up the statement type and source address expression
	stmt->statement_type = THREE_ADDR_CODE_LOAD_STATEMENT;
	stmt->operands.oir.source_address_expression = (addressing_operands_t){base_address, NULL, NULL, 0, NULL, ADDRESSING_MODE_BASE_ADDRESS_ONLY};

	//Important - store the type that we expect to be getting out of memory
	stmt->type_storage.memory_read_write_type = memory_read_type;
	stmt->operands.oir.assignee = assignee;
	
	//And that's it, we'll now just give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a load instruction with a base address and index value(variable offset). This maps
 * to an addressing mode of REGISTERS_ONLY
 */
instruction_t* emit_load_base_address_and_index(three_addr_var_t* assignee, three_addr_var_t* base_address, three_addr_var_t* index, generic_type_t* memory_read_type, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Package up the statement type and source address expression
	stmt->statement_type = THREE_ADDR_CODE_LOAD_STATEMENT;
	stmt->operands.oir.source_address_expression = (addressing_operands_t){base_address, index, NULL, 0, NULL, ADDRESSING_MODE_REGISTERS_ONLY};

	//The base address that we're assigning to
	stmt->operands.oir.assignee = assignee;

	//Important - store the type that we expect to be getting out of memory
	stmt->type_storage.memory_read_write_type = memory_read_type;

	//And give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a load with a base address and a constant offset. This maps to an
 * addressing mode of OFFSET_ONLY
 */
instruction_t* emit_load_base_address_and_constant_offset(three_addr_var_t* assignee, three_addr_var_t* base_address, three_addr_const_t* constant_offset, generic_type_t* memory_read_type, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Package up the statement type and source address expression
	stmt->statement_type = THREE_ADDR_CODE_LOAD_STATEMENT;
	stmt->operands.oir.source_address_expression = (addressing_operands_t){base_address, NULL, constant_offset, 0, NULL, ADDRESSING_MODE_OFFSET_ONLY};

	//The assignee that we're loading into
	stmt->operands.oir.assignee = assignee;

	//Important - store the type that we expect to be getting out of memory
	stmt->type_storage.memory_read_write_type = memory_read_type;

	//And give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a rip-relative load. This maps to an addressing mode of RIP_RELATIVE
 */
instruction_t* emit_load_rip_relative(three_addr_var_t* assignee, three_addr_var_t* rip_relative_variable, three_addr_var_t* instruction_pointer, generic_type_t* memory_read_type, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Package up the statement type and source address expression
	stmt->statement_type = THREE_ADDR_CODE_LOAD_STATEMENT;
	stmt->operands.oir.source_address_expression = (addressing_operands_t){instruction_pointer, NULL, NULL, 0, rip_relative_variable, ADDRESSING_MODE_RIP_RELATIVE};

	//The assignee that we're loading into
	stmt->operands.oir.assignee = assignee;

	//Important - store the type that we expect to be getting out of memory
	stmt->type_storage.memory_read_write_type = memory_read_type;

	//And give it back
	stmt->line_number = line_number;
	return stmt;

}


/**
 * Emit a jump statement where we jump to the block with the ID provided
 */
instruction_t* emit_jmp_instruction(void* jumping_to_block){
	//First allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Let's now populate it with values
	stmt->statement_type = THREE_ADDR_CODE_JUMP_STMT;
	stmt->branch_info.if_block = jumping_to_block;
	//Give the statement back
	return stmt;
}


/**
 * Emit a jump instruction directly
 */
instruction_t* emit_jump_instruction_directly(void* jumping_to_block, instruction_type_t jump_instruction_type){
	//Allocate
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//Directly assign here
	instruction->instruction_type = jump_instruction_type;

	//Point to the jumping to block
	instruction->branch_info.if_block = jumping_to_block;

	return instruction;
}


/**
 * Emit a stack allocation statement
 */
instruction_t* emit_stack_allocation_ir_statement(three_addr_const_t* bytes_to_allocate){
	//Allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//Directly assign the type here
	instruction->statement_type = THREE_ADDR_CODE_STACK_ALLOCATION_STMT;
	
	//Store the constant
	instruction->operands.oir.constant_operand = bytes_to_allocate;

	//And give it back
	return instruction;
}


/**
 * Emit a stack deallocation statement
 */
instruction_t* emit_stack_deallocation_ir_statement(three_addr_const_t* bytes_to_deallocate){
	//Allocate it
	instruction_t* instruction = calloc(1, sizeof(instruction_t));

	//Directly assign the type here
	instruction->statement_type = THREE_ADDR_CODE_STACK_DEALLOCATION_STMT;
	
	//Store the constant
	instruction->operands.oir.constant_operand = bytes_to_deallocate;

	//And give it back
	return instruction;
}


/**
 * Emit a branch statement
 */
instruction_t* emit_branch_statement(void* if_block, void* else_block, three_addr_var_t* relies_on, branch_type_t branch_type, branch_category_t branch_category, u_int32_t line_number){
	//First allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Let's now populate it with values
	stmt->statement_type = THREE_ADDR_CODE_BRANCH_STMT;
	
	//If and else block storage
	stmt->branch_info.if_block = if_block;
	stmt->branch_info.else_block = else_block;

	//Branch type
	stmt->branch_info.branch_type = branch_type;

	//And we'll store the variable that we're making a decision based on here
	stmt->relies_on = relies_on;

	//Store the branch category as well
	stmt->branch_info.branch_category = branch_category;

	//Give the statement back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit an indirect jump statement. The jump statement can take on several different types of jump
 *
 * NOTE: indirect jumps store their addressing mode in the destination address expression
 */
instruction_t* emit_indirect_jump_statement(void* jump_table, three_addr_var_t* index, u_int64_t multiplier){
	//First we allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Let's now populate it with values
	stmt->statement_type = THREE_ADDR_CODE_INDIRECT_JUMP_STMT;
	stmt->operands.oir.destination_address_expression = (addressing_operands_t){NULL, index, NULL, multiplier, NULL, ADDRESSING_MODE_INDEX_AND_SCALE};

	//Store the block that we are jumping to here
	stmt->branch_info.if_block = jump_table;

	//And give it back
	return stmt;
}


/**
 * Emit a function call statement where we're calling the function record provided
 */
instruction_t* emit_function_call_instruction(symtab_function_record_t* func_record, three_addr_var_t* assigned_to, u_int32_t line_number){
	//First allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Let's now populate it with values
	stmt->statement_type = THREE_ADDR_CODE_FUNC_CALL;
	stmt->call_storage.called_function = func_record;
	stmt->operands.oir.assignee = assigned_to;

	//Initially we are not fully lowered
	stmt->call_storage.has_been_lowered = FALSE;

	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit an indirect function call statement. Once emitted, no paramters will have been added in
 */
instruction_t* emit_indirect_function_call_instruction(three_addr_var_t* function_pointer, three_addr_var_t* assigned_to, u_int32_t line_number){
	//First allocate the statement
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Populate it with the appropriate values
	stmt->statement_type = THREE_ADDR_CODE_INDIRECT_FUNC_CALL;
	//We will store the variable for the function that we're calling indirectly in op1
	stmt->operands.oir.operand1 = function_pointer;
	//Mark the assignee
	stmt->operands.oir.assignee = assigned_to;

	//Initially we are not fully lowered
	stmt->call_storage.has_been_lowered = FALSE;

	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit an OIR syscall instruction
 */
instruction_t* emit_system_call_instruction(three_addr_var_t* assigned_to, u_int32_t line_number){
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	/**
	 * Store the statement type. As of now it has not been lowered
	 */
	stmt->statement_type = THREE_ADDR_CODE_SYSTEM_CALL_STMT;
	stmt->call_storage.has_been_lowered = FALSE;

	/**
	 * We know that all system calls will have parameters so allocate them now
	 */
	stmt->call_storage.parameter_results = parameter_results_array_alloc_default_size();
	stmt->operands.oir.assignee = assigned_to;

	stmt->line_number = line_number;
	return stmt;
}


/**
 * Directly emit an f32 constant
 */
three_addr_const_t* emit_f32_constant(float value, generic_type_t* f32_type){
	three_addr_const_t* constant = calloc(1, sizeof(three_addr_const_t));

	/**
	 * Populate all required fields
	 */
	constant->type = f32_type;
	constant->const_type = FLOAT_CONST;
	constant->constant_value.float_constant = value;

	return constant;
}


/**
 * Directly emit an f64 constant
 */
three_addr_const_t* emit_f64_constant(double value, generic_type_t* f64_type){
	three_addr_const_t* constant = calloc(1, sizeof(three_addr_const_t));

	/**
	 * Populate all required fields
	 */
	constant->type = f64_type;
	constant->const_type = DOUBLE_CONST;
	constant->constant_value.double_constant = value;

	return constant;
}


/**
 * Emit a constant directly based on whatever the type given is
 */
three_addr_const_t* emit_direct_integer_or_char_constant(int64_t value, generic_type_t* type){
	//First allocate it
	three_addr_const_t* constant = calloc(1, sizeof(three_addr_const_t));

	//Enums all have internal integers that they translate to
	if(type->type_class == TYPE_CLASS_ENUMERATED){
		type = type->internal_values.enum_integer_type;
	}

	//Store the type here
	constant->type = type;

	//If the type is not a basic type, we leave
	if(type->type_class != TYPE_CLASS_BASIC){
		fprintf(stderr, "Please use a basic type for integer constant emittal\n");
		exit(1);
	}

	//Extract this
	ollie_token_t basic_type_token = type->basic_type_token;
	
	switch(basic_type_token){
		case I64:
			constant->const_type = LONG_CONST;
			constant->constant_value.signed_long_constant = value;
			break;
		case U64:
			constant->const_type = LONG_CONST_FORCE_U;
			constant->constant_value.unsigned_long_constant = value;
			break;
		case I32:
			constant->const_type = INT_CONST;
			constant->constant_value.signed_integer_constant = value;
			break;
		case I16:
			constant->const_type = SHORT_CONST;
			constant->constant_value.signed_short_constant = value;
			break;
		case I8:
			constant->const_type = BYTE_CONST;
			constant->constant_value.signed_byte_constant = value;
			break;
		case U32:
			constant->const_type = INT_CONST_FORCE_U;
			constant->constant_value.unsigned_integer_constant = value;
			break;
		case U16:
			constant->const_type = SHORT_CONST_FORCE_U;
			constant->constant_value.unsigned_short_constant = value;
			break;
		case U8:
			constant->const_type = BYTE_CONST_FORCE_U;
			constant->constant_value.unsigned_byte_constant = value;
			break;
		case CHAR:
			constant->const_type = CHAR_CONST;
			constant->constant_value.char_constant = value;
			break;
		default:
			fprintf(stderr, "Please use an integer or char type for constant emittal");
			exit(1);
	}

	//Give back the constant
	return constant;
}


/**
 * Emit a negation statement
 */
instruction_t* emit_negation_statement(three_addr_var_t* assignee, three_addr_var_t* negatee, u_int32_t line_number){
	//First we'll create the negation
	instruction_t* stmt = calloc(1, sizeof(instruction_t));
	stmt->statement_type = THREE_ADDR_CODE_NEG_STATEMENT;
	
	/**
	 * Package this up with everything that we need
	 */
	stmt->operands.oir.assignee = assignee;
	stmt->operands.oir.operand1 = negatee;
	stmt->line_number = line_number;
	stmt->op = MINUS;

	return stmt;
}


/**
 * Emit a not instruction 
 */
instruction_t* emit_not_instruction(three_addr_var_t* assignee, three_addr_var_t* operand, u_int32_t line_number){
	//First allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	/**
	 * Package this up with everything that we need
	 */
	stmt->statement_type = THREE_ADDR_CODE_BITWISE_NOT_STMT;
	stmt->operands.oir.operand1 = operand;
	stmt->line_number = line_number;
	stmt->operands.oir.assignee = assignee;

	return stmt;
}


/**
 * Emit a logical not statement
 */
instruction_t* emit_logical_not_instruction(three_addr_var_t* assignee, three_addr_var_t* op1, u_int32_t line_number){
	//First allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Let's make it a logical not stmt
	stmt->statement_type = THREE_ADDR_CODE_LOGICAL_NOT_STMT;
	stmt->operands.oir.assignee = assignee;
	//Leave it in here
	stmt->operands.oir.operand1 = op1;

	//Flag that this does have an operator, even though we aren't strictly using it
	stmt->op = EXCLAMATION;

	//Give the stmt back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit an assembly inline statement. Once emitted, these statements are final and are ignored
 * by any future optimizations
 */
instruction_t* emit_asm_inline_instruction(generic_ast_node_t* asm_inline_node, u_int32_t line_number){
	//First we allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//Store the class
	stmt->statement_type = THREE_ADDR_CODE_ASM_INLINE_STMT;

	//Copy this over
	stmt->optional_storage.inlined_assembly = clone_dynamic_string(&(asm_inline_node->string_value));

	//And we're done, now we'll bail out
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a "test if not 0 three address code statement"
 */
instruction_t* emit_test_if_not_zero_statement(three_addr_var_t* destination_variable, three_addr_var_t* being_tested, generic_type_t* testing_type, u_int32_t line_number){
	//First we allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//The assignee/op1 is passed through
	stmt->operands.oir.assignee = destination_variable;
	stmt->operands.oir.operand1 = being_tested;

	//Note what kind of node this is
	stmt->statement_type = THREE_ADDR_CODE_TEST_IF_NOT_ZERO_STMT;

	/**
	 * Store the type that we're testing based off of inside of the instruction's type storage. Remember
	 * that this may be different than the operand's type, so it's important to store
	 */
	stmt->type_storage.result_type = testing_type;

	//And give the statement back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a "test if not 0 three address code statement"
 */
instruction_t* emit_test_if_not_zero_for_const_statement(three_addr_var_t* destination_variable, three_addr_const_t* being_tested, generic_type_t* testing_type,  u_int32_t line_number){
	//First we allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//The assignee/op1 is passed through
	stmt->operands.oir.assignee = destination_variable;
	stmt->operands.oir.constant_operand = being_tested;

	/**
	 * Store the type that we're testing based off of inside of the instruction's type storage. Remember
	 * that this may be different than the operand's type, so it's important to store
	 */
	stmt->type_storage.result_type = testing_type;

	//Note what kind of node this is
	stmt->statement_type = THREE_ADDR_CODE_TEST_IF_NOT_ZERO_STMT;

	//And give the statement back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Emit a fully formed global variable OIR address calculation lea
 *
 * This will always produce instructions like: t8 <- global_var(%rip)
 */
instruction_t* emit_global_variable_address_calculation_oir(three_addr_var_t* assignee, three_addr_var_t* global_variable, three_addr_var_t* instruction_pointer, u_int32_t line_number){
	//Get the intstruction out
	instruction_t* lea = calloc(1, sizeof(instruction_t));

	//This will be leaq always
	lea->statement_type = THREE_ADDR_CODE_LEA_STMT;
	lea->operands.oir.source_address_expression = (addressing_operands_t){instruction_pointer, NULL, NULL, 0, global_variable, ADDRESSING_MODE_RIP_RELATIVE};

	//We already know what the destination will be
	lea->operands.oir.assignee = assignee;

	//And give it back
	lea->line_number = line_number;
	return lea;
}


/**
 * Emit a fully formed global variable OIR address calculation with offset lea
 *
 * This will always produce instructions like: t8 <- 4+global_var(%rip)
 */
instruction_t* emit_global_variable_address_calculation_with_offset_oir(three_addr_var_t* assignee, three_addr_var_t* global_variable, three_addr_var_t* instruction_pointer, three_addr_const_t* constant, u_int32_t line_number){
	//Get the intstruction out
	instruction_t* lea = calloc(1, sizeof(instruction_t));

	//This will be leaq always
	lea->statement_type = THREE_ADDR_CODE_LEA_STMT;
	lea->operands.oir.source_address_expression = (addressing_operands_t){instruction_pointer, NULL, constant, 0, global_variable, ADDRESSING_MODE_RIP_RELATIVE_WITH_OFFSET};

	//We already know what the destination will be
	lea->operands.oir.assignee = assignee;

	//And give it back
	lea->line_number = line_number;
	return lea;
}


/**
 * Emit a fully formed global variable x86 address calculation lea
 *
 * This will always produce instructions like: leaq global_var(%rip), t8
 */
instruction_t* emit_global_variable_address_calculation_x86(three_addr_var_t* global_variable, three_addr_var_t* instruction_pointer, generic_type_t* u64, u_int32_t line_number){
	//Emit a temp var that is always a u64(memory address)
	three_addr_var_t* destination = emit_temp_var(u64);

	//Get the intstruction out
	instruction_t* lea = calloc(1, sizeof(instruction_t));

	//This will be leaq always
	lea->instruction_type = LEAQ;

	//Global var address calc mode
	lea->operands.x86.addressing_mode = ADDRESSING_MODE_RIP_RELATIVE;

	//We already know what the destination will be
	lea->operands.x86.destination_register = destination;

	//Address calc reg 1 is the instruction pointer(relative addressing)
	lea->operands.x86.address_register1 = instruction_pointer;

	//The second address register is the rip offset variable that we're after
	lea->operands.x86.rip_offset_var = global_variable;

	//And give it back
	lea->line_number = line_number;
	return lea;
}


/**
 * Emit a special elaborative parameter offset that represents the 4 reserved bytes plus any padding before
 * we can even get into elaborative parameters themselves
 */
instruction_t* emit_elaborative_param_offset(three_addr_var_t* result, three_addr_var_t* elaborative_param, u_int32_t line_number){
	//Allocate it
	instruction_t* stmt = calloc(1, sizeof(instruction_t));

	//This is an elaborative param type
	stmt->statement_type = THREE_ADDR_CODE_ELABORATIVE_PARAM_OFFSET;

	//Store the result/op1
	stmt->operands.oir.assignee = result;
	stmt->operands.oir.operand1 = elaborative_param;

	//Give it back
	stmt->line_number = line_number;
	return stmt;
}


/**
 * Sum a constant by a raw int64_t value
 * 
 * NOTE: The result is always stored in the first one, and the first one will become 
 * a long constant. This is specifically designed for lea simplification/address computation
 */
three_addr_const_t* sum_constant_with_raw_int64_value(three_addr_const_t* constant, generic_type_t* i64_type, int64_t raw_constant){
	//Go based on the first one's type
	switch(constant->const_type){
		case INT_CONST_FORCE_U:
			//Reassign
			constant->constant_value.signed_long_constant = constant->constant_value.unsigned_integer_constant;

			//Multiply
			constant->constant_value.signed_long_constant += raw_constant;

			break;

		case INT_CONST:
			//Reassign
			constant->constant_value.signed_long_constant = constant->constant_value.signed_integer_constant;

			//Multiply
			constant->constant_value.signed_long_constant += raw_constant;

			break;

		case LONG_CONST_FORCE_U:
			//Reassign
			constant->constant_value.signed_long_constant = constant->constant_value.unsigned_long_constant;

			//Multiply
			constant->constant_value.signed_long_constant += raw_constant;

			break;

		case LONG_CONST:
			//Multiply
			constant->constant_value.signed_long_constant += raw_constant;

			break;

		case CHAR_CONST:
			//Reassign
			constant->constant_value.signed_long_constant = constant->constant_value.char_constant;

			//Multiply
			constant->constant_value.signed_long_constant += raw_constant;

			break;

		//This should never happen
		default:
			printf("Fatal internal compiler error: Unsupported constant addition operation\n");
			exit(1);
	}

	//This will always be forced to be an i64
	constant->type = i64_type;
	constant->const_type = LONG_CONST;

	//Give it back for clarity
	return constant;
}


/**
 * Multiply a constant by a raw int64_t value
 * 
 * NOTE: The result is always stored in the first one, and the first one will become 
 * a long constant. This is specifically designed for lea simplification
 */
three_addr_const_t* multiply_constant_by_raw_int64_value(three_addr_const_t* constant, generic_type_t* i64_type, int64_t raw_constant){
	//Go based on the first one's type
	switch(constant->const_type){
		case SHORT_CONST:
			//Reassign
			constant->constant_value.signed_long_constant = constant->constant_value.signed_short_constant;

			//Multiply
			constant->constant_value.signed_long_constant *= raw_constant;

			break;

		case SHORT_CONST_FORCE_U:
			//Reassign
			constant->constant_value.signed_long_constant = constant->constant_value.unsigned_short_constant;

			//Multiply
			constant->constant_value.signed_long_constant *= raw_constant;

			break;

		case INT_CONST_FORCE_U:
			//Reassign
			constant->constant_value.signed_long_constant = constant->constant_value.unsigned_integer_constant;

			//Multiply
			constant->constant_value.signed_long_constant *= raw_constant;

			break;

		case INT_CONST:
			//Reassign
			constant->constant_value.signed_long_constant = constant->constant_value.signed_integer_constant;

			//Multiply
			constant->constant_value.signed_long_constant *= raw_constant;

			break;

		case LONG_CONST_FORCE_U:
			//Reassign
			constant->constant_value.signed_long_constant = constant->constant_value.unsigned_long_constant;

			//Multiply
			constant->constant_value.signed_long_constant *= raw_constant;

			break;

		case LONG_CONST:
			//Multiply
			constant->constant_value.signed_long_constant *= raw_constant;

			break;

		case CHAR_CONST:
			//Reassign
			constant->constant_value.signed_long_constant = constant->constant_value.char_constant;

			//Multiply
			constant->constant_value.signed_long_constant *= raw_constant;

			break;

		//This should never happen
		default:
			printf("Fatal internal compiler error: Unsupported constant multiplication operation\n");
			exit(1);
	}

	//This will always be forced to be an i64
	constant->type = i64_type;
	constant->const_type = LONG_CONST;

	//Give it back for clarity
	return constant;
}


/**
 * Coerce the given three address constant to be of the given "new type". This will internally modify
 * the constant value by putting it through C's converting move process, which is identical to Ollie's,
 * so we will be set for this
 */
void coerce_three_address_constant_to_given_type(three_addr_const_t* constant, generic_type_t* new_type){
	/**
	 * Extract the new type's basic type token. If we have a  pointer,
	 * we will need to internally consider it as a U64 for the reasons of
	 * conversion. This will not impact the end type and will only impact
	 * our internal logic here
	 */
	ollie_token_t basic_type_token = new_type->basic_type_token;
	if(new_type->type_class == TYPE_CLASS_POINTER){
		basic_type_token = U64;
	}

	switch(constant->const_type){
		/**
		 * Now in here, we'll go based on the basic type of what our inferred
		 * type is and perform a move operation(just reassignment) to have the appropriate
		 * expansion
		 */
		case CHAR_CONST: {
			switch(basic_type_token){
				case U8:
					constant->const_type = BYTE_CONST_FORCE_U;
					constant->constant_value.unsigned_byte_constant = constant->constant_value.char_constant;
					break;

				case I8:
					constant->const_type = BYTE_CONST;
					constant->constant_value.signed_byte_constant = constant->constant_value.char_constant;
					break;

				case U16:
					constant->const_type = SHORT_CONST_FORCE_U;
					constant->constant_value.unsigned_short_constant = constant->constant_value.char_constant;
					break;
					
				case I16:
					constant->const_type = SHORT_CONST;
					constant->constant_value.signed_short_constant = constant->constant_value.char_constant;
					break;

				case U32:
					constant->const_type = INT_CONST;
					constant->constant_value.unsigned_integer_constant = constant->constant_value.char_constant;
					break;

				case I32:
					constant->const_type = INT_CONST;
					constant->constant_value.signed_integer_constant = constant->constant_value.char_constant;
					break;

				case F32:
					constant->const_type = FLOAT_CONST;
					constant->constant_value.float_constant = constant->constant_value.char_constant;
					break;

				case I64:
					constant->const_type = LONG_CONST;
					constant->constant_value.signed_long_constant = constant->constant_value.char_constant;
					break;

				case U64:
					constant->const_type = LONG_CONST_FORCE_U;
					constant->constant_value.unsigned_long_constant = constant->constant_value.char_constant;
					break;

				case F64:
					constant->const_type = DOUBLE_CONST;
					constant->constant_value.double_constant = constant->constant_value.char_constant;
					break;

				default:
					break;
			}

			break;
		}

		case BYTE_CONST: {
			switch(basic_type_token){
				case CHAR:
					constant->const_type = CHAR_CONST;
					constant->constant_value.char_constant = constant->constant_value.signed_byte_constant;
					break;

				case U8:
					constant->const_type = BYTE_CONST_FORCE_U;
					constant->constant_value.unsigned_byte_constant = constant->constant_value.signed_byte_constant;
					break;

				case U16:
					constant->const_type = SHORT_CONST_FORCE_U;
					constant->constant_value.unsigned_short_constant = constant->constant_value.signed_byte_constant;
					break;
					
				case I16:
					constant->const_type = SHORT_CONST;
					constant->constant_value.signed_short_constant = constant->constant_value.signed_byte_constant;
					break;

				case U32:
					constant->const_type = INT_CONST_FORCE_U;
					constant->constant_value.unsigned_integer_constant = constant->constant_value.signed_byte_constant;
					break;

				case I32:
					constant->const_type = INT_CONST;
					constant->constant_value.signed_integer_constant = constant->constant_value.signed_byte_constant;
					break;

				case F32:
					constant->const_type = FLOAT_CONST;
					constant->constant_value.float_constant = constant->constant_value.signed_byte_constant;
					break;

				case I64:
					constant->const_type = LONG_CONST;
					constant->constant_value.signed_long_constant = constant->constant_value.signed_byte_constant;
					break;

				case U64:
					constant->const_type = LONG_CONST_FORCE_U;
					constant->constant_value.unsigned_long_constant = constant->constant_value.signed_byte_constant;
					break;

				case F64:
					constant->const_type = DOUBLE_CONST;
					constant->constant_value.double_constant = constant->constant_value.signed_byte_constant;
					break;

				default:
					break;
			}

			break;
		}

		case BYTE_CONST_FORCE_U: {
			switch(basic_type_token){
				case CHAR:
					constant->const_type = CHAR_CONST;
					constant->constant_value.char_constant = constant->constant_value.unsigned_byte_constant;
					break;

				case I8:
					constant->const_type = BYTE_CONST;
					constant->constant_value.signed_byte_constant = constant->constant_value.unsigned_byte_constant;
					break;

				case U16:
					constant->const_type = SHORT_CONST_FORCE_U;
					constant->constant_value.unsigned_short_constant = constant->constant_value.unsigned_byte_constant;
					break;
					
				case I16:
					constant->const_type = SHORT_CONST;
					constant->constant_value.signed_short_constant = constant->constant_value.unsigned_byte_constant;
					break;

				case U32:
					constant->const_type = INT_CONST_FORCE_U;
					constant->constant_value.unsigned_integer_constant = constant->constant_value.unsigned_byte_constant;
					break;

				case I32:
					constant->const_type = INT_CONST;
					constant->constant_value.signed_integer_constant = constant->constant_value.unsigned_byte_constant;
					break;

				case F32:
					constant->const_type = FLOAT_CONST;
					constant->constant_value.float_constant = constant->constant_value.unsigned_byte_constant;
					break;

				case I64:
					constant->const_type = LONG_CONST;
					constant->constant_value.signed_long_constant = constant->constant_value.unsigned_byte_constant;
					break;

				case U64:
					constant->const_type = LONG_CONST_FORCE_U;
					constant->constant_value.unsigned_long_constant = constant->constant_value.unsigned_byte_constant;
					break;

				case F64:
					constant->const_type = DOUBLE_CONST;
					constant->constant_value.double_constant = constant->constant_value.unsigned_byte_constant;
					break;

				default:
					break;
			}

			break;
		}

		case SHORT_CONST: {
			switch(basic_type_token){
				case CHAR:
					constant->const_type = CHAR_CONST;
					constant->constant_value.char_constant = constant->constant_value.signed_short_constant;
					break;

				case I8:
					constant->const_type = BYTE_CONST;
					constant->constant_value.signed_byte_constant = constant->constant_value.signed_short_constant;
					break;

				case U8:
					constant->const_type = BYTE_CONST_FORCE_U;
					constant->constant_value.unsigned_byte_constant = constant->constant_value.signed_short_constant;
					break;

				case U16:
					constant->const_type = SHORT_CONST_FORCE_U;
					constant->constant_value.unsigned_short_constant = constant->constant_value.signed_short_constant;
					break;

				case U32:
					constant->const_type = INT_CONST_FORCE_U;
					constant->constant_value.unsigned_integer_constant = constant->constant_value.signed_short_constant;
					break;

				case I32:
					constant->const_type = INT_CONST;
					constant->constant_value.signed_integer_constant = constant->constant_value.signed_short_constant;
					break;

				case F32:
					constant->const_type = FLOAT_CONST;
					constant->constant_value.float_constant = constant->constant_value.signed_short_constant;
					break;

				case I64:
					constant->const_type = LONG_CONST;
					constant->constant_value.signed_long_constant = constant->constant_value.signed_short_constant;
					break;

				case U64:
					constant->const_type = LONG_CONST_FORCE_U;
					constant->constant_value.unsigned_long_constant = constant->constant_value.signed_short_constant;
					break;

				case F64:
					constant->const_type = DOUBLE_CONST;
					constant->constant_value.double_constant = constant->constant_value.signed_short_constant;
					break;

				default:
					break;
			}
		
			break;
		}

		case SHORT_CONST_FORCE_U: {
			switch(basic_type_token){
				case CHAR:
					constant->const_type = CHAR_CONST;
					constant->constant_value.char_constant = constant->constant_value.unsigned_short_constant;
					break;

				case I8:
					constant->const_type = BYTE_CONST;
					constant->constant_value.signed_byte_constant = constant->constant_value.unsigned_short_constant;
					break;

				case U8:
					constant->const_type = BYTE_CONST_FORCE_U;
					constant->constant_value.unsigned_byte_constant = constant->constant_value.unsigned_short_constant;
					break;

				case I16:
					constant->const_type = SHORT_CONST;
					constant->constant_value.signed_short_constant = constant->constant_value.unsigned_short_constant;
					break;

				case U32:
					constant->const_type = INT_CONST_FORCE_U;
					constant->constant_value.unsigned_integer_constant = constant->constant_value.unsigned_short_constant;
					break;

				case I32:
					constant->const_type = INT_CONST;
					constant->constant_value.signed_integer_constant = constant->constant_value.unsigned_short_constant;
					break;

				case F32:
					constant->const_type = FLOAT_CONST;
					constant->constant_value.float_constant = constant->constant_value.unsigned_short_constant;
					break;

				case I64:
					constant->const_type = LONG_CONST;
					constant->constant_value.signed_long_constant = constant->constant_value.unsigned_short_constant;
					break;

				case U64:
					constant->const_type = LONG_CONST_FORCE_U;
					constant->constant_value.unsigned_long_constant = constant->constant_value.unsigned_short_constant;
					break;

				case F64:
					constant->const_type = DOUBLE_CONST;
					constant->constant_value.double_constant = constant->constant_value.unsigned_short_constant;
					break;

				default:
					break;
			}

			break;
		}

		case INT_CONST_FORCE_U: {
			switch(basic_type_token){
				case CHAR:
					constant->const_type = CHAR_CONST;
					constant->constant_value.char_constant = constant->constant_value.unsigned_integer_constant;
					break;

				case I8:
					constant->const_type = BYTE_CONST;
					constant->constant_value.signed_byte_constant = constant->constant_value.unsigned_integer_constant;
					break;

				case U8:
					constant->const_type = BYTE_CONST_FORCE_U;
					constant->constant_value.unsigned_byte_constant = constant->constant_value.unsigned_integer_constant;
					break;

				case I16:
					constant->const_type = SHORT_CONST;
					constant->constant_value.signed_short_constant = constant->constant_value.unsigned_integer_constant;
					break;

				case U16:
					constant->const_type = SHORT_CONST_FORCE_U;
					constant->constant_value.unsigned_short_constant = constant->constant_value.unsigned_integer_constant;
					break;

				case I32:
					constant->const_type = INT_CONST;
					constant->constant_value.signed_integer_constant = constant->constant_value.unsigned_integer_constant;
					break;

				case F32:
					constant->const_type = FLOAT_CONST;
					constant->constant_value.float_constant = constant->constant_value.unsigned_integer_constant;
					break;

				case I64:
					constant->const_type = LONG_CONST;
					constant->constant_value.signed_long_constant = constant->constant_value.unsigned_integer_constant;
					break;

				case U64:
					constant->const_type = LONG_CONST_FORCE_U;
					constant->constant_value.unsigned_long_constant = constant->constant_value.unsigned_integer_constant;
					break;

				case F64:
					constant->const_type = DOUBLE_CONST;
					constant->constant_value.double_constant = constant->constant_value.unsigned_integer_constant;
					break;

				default:
					break;
			}

			break;
		}

		case INT_CONST: {
			switch(basic_type_token){
				case CHAR:
					constant->const_type = CHAR_CONST;
					constant->constant_value.char_constant = constant->constant_value.signed_integer_constant;
					break;

				case I8:
					constant->const_type = BYTE_CONST;
					constant->constant_value.signed_byte_constant = constant->constant_value.signed_integer_constant;
					break;

				case U8:
					constant->const_type = BYTE_CONST_FORCE_U;
					constant->constant_value.unsigned_byte_constant = constant->constant_value.signed_integer_constant;
					break;

				case I16:
					constant->const_type = SHORT_CONST;
					constant->constant_value.signed_short_constant = constant->constant_value.signed_integer_constant;
					break;

				case U16:
					constant->const_type = SHORT_CONST_FORCE_U;
					constant->constant_value.unsigned_short_constant = constant->constant_value.signed_integer_constant;
					break;

				case U32:
					constant->const_type = INT_CONST_FORCE_U;
					constant->constant_value.unsigned_integer_constant = constant->constant_value.signed_integer_constant;
					break;

				case F32:
					constant->const_type = FLOAT_CONST;
					constant->constant_value.float_constant = constant->constant_value.signed_integer_constant;
					break;

				case I64:
					constant->const_type = LONG_CONST;
					constant->constant_value.signed_long_constant = constant->constant_value.signed_integer_constant;
					break;

				case U64:
					constant->const_type = LONG_CONST_FORCE_U;
					constant->constant_value.unsigned_long_constant = constant->constant_value.signed_integer_constant;
					break;

				case F64:
					constant->const_type = DOUBLE_CONST;
					constant->constant_value.double_constant = constant->constant_value.signed_integer_constant;
					break;

				default:
					break;
			}

			break;
		}

		//Floats can be coerced into being ints(signed/unsigned), longs(signed/unsigned) and double
		case FLOAT_CONST: {
			switch(basic_type_token){
				case I32:
					constant->const_type = INT_CONST;
					constant->constant_value.signed_integer_constant = constant->constant_value.float_constant;
					break;
				case U32:
					constant->const_type = INT_CONST_FORCE_U;
					constant->constant_value.unsigned_integer_constant = constant->constant_value.float_constant;
					break;

				case I64:
					constant->const_type = LONG_CONST;
					constant->constant_value.signed_long_constant = constant->constant_value.float_constant;
					break;

				case U64:
					constant->const_type = LONG_CONST_FORCE_U;
					constant->constant_value.unsigned_long_constant = constant->constant_value.float_constant;
					break;

				case F64:
					constant->const_type = DOUBLE_CONST;
					constant->constant_value.double_constant = constant->constant_value.float_constant;
					break;

				default:
					break;
			}

			break;
		}

		case LONG_CONST_FORCE_U: {
			switch(basic_type_token){
				case U8:
					constant->const_type = BYTE_CONST_FORCE_U;
					constant->constant_value.unsigned_byte_constant = constant->constant_value.unsigned_long_constant;
					break;

				case I8:
					constant->const_type = BYTE_CONST;
					constant->constant_value.signed_byte_constant = constant->constant_value.unsigned_long_constant;
					break;

				case U16:
					constant->const_type = SHORT_CONST_FORCE_U;
					constant->constant_value.unsigned_short_constant = constant->constant_value.unsigned_long_constant;
					break;
					
				case I16:
					constant->const_type = SHORT_CONST;
					constant->constant_value.signed_short_constant = constant->constant_value.unsigned_long_constant;
					break;

				case U32:
					constant->const_type = INT_CONST;
					constant->constant_value.unsigned_integer_constant = constant->constant_value.unsigned_long_constant;
					break;

				case I32:
					constant->const_type = INT_CONST;
					constant->constant_value.signed_integer_constant = constant->constant_value.unsigned_long_constant;
					break;

				case I64:
					constant->const_type = LONG_CONST;
					constant->constant_value.signed_long_constant = constant->constant_value.unsigned_long_constant;
					break;

				case F64:
					constant->const_type = DOUBLE_CONST;
					constant->constant_value.double_constant = constant->constant_value.unsigned_long_constant;
					break;

				default:
					break;
			}

			break;
		}

		case LONG_CONST: {
			switch(basic_type_token){
				case U8:
					constant->const_type = BYTE_CONST_FORCE_U;
					constant->constant_value.unsigned_byte_constant = constant->constant_value.signed_long_constant;
					break;

				case I8:
					constant->const_type = BYTE_CONST;
					constant->constant_value.signed_byte_constant = constant->constant_value.signed_long_constant;
					break;

				case U16:
					constant->const_type = SHORT_CONST_FORCE_U;
					constant->constant_value.unsigned_short_constant = constant->constant_value.signed_long_constant;
					break;
					
				case I16:
					constant->const_type = SHORT_CONST;
					constant->constant_value.signed_short_constant = constant->constant_value.signed_long_constant;
					break;

				case U32:
					constant->const_type = INT_CONST;
					constant->constant_value.unsigned_integer_constant = constant->constant_value.signed_long_constant;
					break;

				case I32:
					constant->const_type = INT_CONST;
					constant->constant_value.signed_integer_constant = constant->constant_value.signed_long_constant;
					break;

				case U64:
					constant->const_type = LONG_CONST_FORCE_U;
					constant->constant_value.unsigned_long_constant = constant->constant_value.signed_long_constant;
					break;

				case F64:
					constant->const_type = DOUBLE_CONST;
					constant->constant_value.double_constant = constant->constant_value.signed_long_constant;
					break;

				default:
					break;
			}

			break;
		}

		//Doubles can only ever be coerced to a long due to the 64-bit nature
		case DOUBLE_CONST: {
			switch(basic_type_token){
				case U64:
					constant->const_type = LONG_CONST_FORCE_U;
					constant->constant_value.unsigned_long_constant = constant->constant_value.double_constant;
					break;
					
				case I64:
					constant->const_type = LONG_CONST;
					constant->constant_value.signed_long_constant = constant->constant_value.double_constant;
					break;

				default:
					break;
			}

			break;
		}

		//This should never happen
		default: {
			printf("Fatal internal compiler error: Unsupported constant type found in coercer %d.\n", constant->const_type);
			exit(1);
		}
	}
}


/**
 * Negate a three address constant
 */
three_addr_const_t* negate_three_address_consant(three_addr_const_t* constant){
	//Go based on the first one's type
	switch(constant->const_type){
		case SHORT_CONST:
			constant->constant_value.signed_short_constant *= -1;
			break;

		case SHORT_CONST_FORCE_U:
			constant->constant_value.unsigned_short_constant *= -1;
			break;

		case INT_CONST_FORCE_U:
			constant->constant_value.unsigned_integer_constant *= -1;
			break;

		case INT_CONST:
			constant->constant_value.signed_integer_constant *= -1;
			break;

		case LONG_CONST_FORCE_U:
			constant->constant_value.unsigned_long_constant *= -1;
			break;

		case LONG_CONST:
			constant->constant_value.signed_long_constant *= -1;
			break;

		case CHAR_CONST:
			constant->constant_value.char_constant *= -1;
			break;

		case FLOAT_CONST:
			constant->constant_value.float_constant *= -1;
			break;

		case DOUBLE_CONST:
			constant->constant_value.double_constant *= -1;
			break;

		//This should never happen
		default:
			printf("Fatal internal compiler error: Unsupported constant negation operation\n");
			exit(1);
	}

	//Give it back for clarity
	return constant;
}


/**
 * Multiply two constants together
 * 
 * NOTE: The result is always stored in the first one
 */
void multiply_constants(three_addr_const_t* constant1, three_addr_const_t* constant2){
	switch(constant1->const_type){
		case INT_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant *= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_integer_constant *= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant *= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_integer_constant *= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_integer_constant *= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant *= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_integer_constant *= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant *= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_integer_constant *= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant multiplication operation\n");
					exit(1);
			}

			break;

		case INT_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant *= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_integer_constant *= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant *= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_integer_constant *= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_integer_constant *= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant *= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_integer_constant *= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant *= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_integer_constant *= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant multiplication operation\n");
					exit(1);
			}

			break;

		case BYTE_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant *= constant2->constant_value.unsigned_integer_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_byte_constant *= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant *= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_byte_constant *= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_byte_constant *= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant *= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_byte_constant *= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant *= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_byte_constant *= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant multiplication operation\n");
					exit(1);
			}
			
			break;

		case BYTE_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant *= constant2->constant_value.unsigned_integer_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_byte_constant *= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant *= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_byte_constant *= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_byte_constant *= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant *= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_byte_constant *= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant *= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_byte_constant *= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant multiplication operation\n");
					exit(1);
			}
			
			break;

		case LONG_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant *= constant2->constant_value.unsigned_integer_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_long_constant *= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant *= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_long_constant *= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_long_constant *= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant *= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_long_constant *= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant *= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_long_constant *= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant multiplication operation\n");
					exit(1);
			}
			
			break;

		case LONG_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant *= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_long_constant *= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant *= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_long_constant *= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_long_constant *= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant *= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_long_constant *= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant *= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_long_constant *= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant multiplication operation\n");
					exit(1);
			}

			break;

		case SHORT_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant *= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_short_constant *= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant *= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_short_constant *= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_short_constant *= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant *= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_short_constant *= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant *= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_short_constant *= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant multiplication operation\n");
					exit(1);
			}

			break;
			

		case SHORT_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant *= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_short_constant *= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant *= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_short_constant *= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_short_constant *= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant *= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_short_constant *= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant *= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_short_constant *= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant multiplication operation\n");
					exit(1);
			}

			break;

		case CHAR_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.char_constant *= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.char_constant *= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.char_constant *= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.char_constant *= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.char_constant *= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.char_constant *= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.char_constant *= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.char_constant *= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.char_constant *= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant multiplication operation\n");
					exit(1);
			}

			break;

		default:
			printf("Fatal internal compiler error: Unsupported constant multiplication operation\n");
			exit(1);
	}
}


/**
 * Emit the sum of two given constants. The result will overwrite the first constant given
 *
 * NOTE: The result is always stored in the first one
 *
 * When we are adding constants, we need to account for the special case where we have a 
 * stack passed memory address as a constant. This is not really a constant, but we
 * can still use the internal "constant_adjustment" to do arithmetic here
 */
void add_constants(three_addr_const_t* constant1, three_addr_const_t* constant2){
	switch(constant1->const_type){
		case INT_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant += constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_integer_constant += constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant += constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_integer_constant += constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_integer_constant += constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant += constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_integer_constant += constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant += constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_integer_constant += constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant addition operation\n");
					exit(1);
			}

			break;

		case INT_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant += constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_integer_constant += constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant += constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_integer_constant += constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_integer_constant += constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant += constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_integer_constant += constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant += constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_integer_constant += constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant addition operation\n");
					exit(1);
			}

			break;

		case BYTE_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant += constant2->constant_value.unsigned_integer_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_byte_constant += constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant += constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_byte_constant += constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_byte_constant += constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant += constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_byte_constant += constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant += constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_byte_constant += constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant addition operation\n");
					exit(1);
			}
			
			break;

		case BYTE_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant += constant2->constant_value.unsigned_integer_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_byte_constant += constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant += constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_byte_constant += constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_byte_constant += constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant += constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_byte_constant += constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant += constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_byte_constant += constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant addition operation\n");
					exit(1);
			}
			
			break;

		case LONG_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant += constant2->constant_value.unsigned_integer_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_long_constant += constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant += constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_long_constant += constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_long_constant += constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant += constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_long_constant += constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant += constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_long_constant += constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant addition operation\n");
					exit(1);
			}
			
			break;

		case LONG_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant += constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_long_constant += constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant += constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_long_constant += constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_long_constant += constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant += constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_long_constant += constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant += constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_long_constant += constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant addition operation\n");
					exit(1);
			}

			break;

		case SHORT_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant += constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_short_constant += constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant += constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_short_constant += constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_short_constant += constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant += constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_short_constant += constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant += constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_short_constant += constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant addition operation\n");
					exit(1);
			}

			break;
			

		case SHORT_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant += constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_short_constant += constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant += constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_short_constant += constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_short_constant += constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant += constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_short_constant += constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant += constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_short_constant += constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant addition operation\n");
					exit(1);
			}

			break;

		case CHAR_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.char_constant += constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.char_constant += constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.char_constant += constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.char_constant += constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.char_constant += constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.char_constant += constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.char_constant += constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.char_constant += constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.char_constant += constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant addition operation\n");
					exit(1);
			}

			break;

		/**
		 * Special case with our stack passed parameter offset. We can only use the constant adjustment,
		 * not the actual constant itself because we don't know what it is yet. We guarantee that this
		 * will always be constant1
		 */
		case STACK_PASSED_PARAM_OFFSET:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_adjustment += constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_adjustment += constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_adjustment += constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_adjustment += constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_adjustment += constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_adjustment += constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_adjustment += constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_adjustment += constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_adjustment += constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant addition operation\n");
					exit(1);
			}

			break;

		default:
			printf("Fatal internal compiler error: Unsupported constant addition operation\n");
			exit(1);
	}
}


/**
 * Emit the difference of two given constants. The result will overwrite the first constant given
 *
 * NOTE: The result is always stored in the first one
 *
 * When we are subtracting constants, we need to account for the special case where we have a 
 * stack passed memory address as a constant. This is not really a constant, but we
 * can still use the internal "constant_adjustment" to do arithmetic here
 */
void subtract_constants(three_addr_const_t* constant1, three_addr_const_t* constant2){
	switch(constant1->const_type){
		case INT_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant -= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_integer_constant -= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant -= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_integer_constant -= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_integer_constant -= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant -= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_integer_constant -= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant -= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_integer_constant -= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant subtraction operation\n");
					exit(1);
			}

			break;

		case INT_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant -= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_integer_constant -= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant -= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_integer_constant -= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_integer_constant -= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant -= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_integer_constant -= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant -= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_integer_constant -= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant subtraction operation\n");
					exit(1);
			}

			break;

		case BYTE_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant -= constant2->constant_value.unsigned_integer_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_byte_constant -= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant -= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_byte_constant -= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_byte_constant -= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant -= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_byte_constant -= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant -= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_byte_constant -= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant subtraction operation\n");
					exit(1);
			}
			
			break;

		case BYTE_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant -= constant2->constant_value.unsigned_integer_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_byte_constant -= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant -= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_byte_constant -= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_byte_constant -= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant -= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_byte_constant -= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant -= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_byte_constant -= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant subtraction operation\n");
					exit(1);
			}
			
			break;

		case LONG_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant -= constant2->constant_value.unsigned_integer_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_long_constant -= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant -= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_long_constant -= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_long_constant -= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant -= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_long_constant -= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant -= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_long_constant -= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant subtraction operation\n");
					exit(1);
			}
			
			break;

		case LONG_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant -= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_long_constant -= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant -= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_long_constant -= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_long_constant -= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant -= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_long_constant -= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant -= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_long_constant -= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant subtraction operation\n");
					exit(1);
			}

			break;

		case SHORT_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant -= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_short_constant -= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant -= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_short_constant -= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_short_constant -= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant -= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_short_constant -= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant -= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_short_constant -= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant subtraction operation\n");
					exit(1);
			}

			break;
			

		case SHORT_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant -= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_short_constant -= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant -= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_short_constant -= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_short_constant -= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant -= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_short_constant -= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant -= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_short_constant -= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant subtraction operation\n");
					exit(1);
			}

			break;

		case CHAR_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.char_constant -= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.char_constant -= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.char_constant -= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.char_constant -= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.char_constant -= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.char_constant -= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.char_constant -= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.char_constant -= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.char_constant -= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant subtraction operation\n");
					exit(1);
			}

			break;

		/**
		 * Special case with our stack passed parameter offset. We can only use the constant adjustment,
		 * not the actual constant itself because we don't know what it is yet. We guarantee that this
		 * will always be constant1
		 */
		case STACK_PASSED_PARAM_OFFSET:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_adjustment -= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_adjustment -= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_adjustment -= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_adjustment -= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_adjustment -= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_adjustment -= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_adjustment -= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_adjustment -= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_adjustment -= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant addition operation\n");
					exit(1);
			}

			break;

		default:
			printf("Fatal internal compiler error: Unsupported constant subtraction operation\n");
			exit(1);
	}
}


/**
 * Emit the right shift of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 >> constant2
 */
void right_shift_constants(three_addr_const_t* constant1, three_addr_const_t* constant2){
	switch(constant1->const_type){
		case INT_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant >>= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_integer_constant >>= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant >>= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_integer_constant >>= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_integer_constant >>= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant >>= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_integer_constant >>= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant >>= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_integer_constant >>= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant right shift operation\n");
					exit(1);
			}

			break;

		case INT_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant >>= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_integer_constant >>= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant >>= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_integer_constant >>= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_integer_constant >>= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant >>= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_integer_constant >>= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant >>= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_integer_constant >>= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant right shift operation\n");
					exit(1);
			}

			break;

		case BYTE_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant >>= constant2->constant_value.unsigned_integer_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_byte_constant >>= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant >>= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_byte_constant >>= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_byte_constant >>= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant >>= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_byte_constant >>= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant >>= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_byte_constant >>= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant right shift operation\n");
					exit(1);
			}
			
			break;

		case BYTE_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant >>= constant2->constant_value.unsigned_integer_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_byte_constant >>= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant >>= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_byte_constant >>= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_byte_constant >>= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant >>= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_byte_constant >>= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant >>= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_byte_constant >>= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant right shift operation\n");
					exit(1);
			}
			
			break;

		case LONG_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant >>= constant2->constant_value.unsigned_integer_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_long_constant >>= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant >>= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_long_constant >>= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_long_constant >>= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant >>= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_long_constant >>= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant >>= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_long_constant >>= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant right shift operation\n");
					exit(1);
			}
			
			break;

		case LONG_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant >>= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_long_constant >>= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant >>= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_long_constant >>= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_long_constant >>= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant >>= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_long_constant >>= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant >>= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_long_constant >>= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant right shift operation\n");
					exit(1);
			}

			break;

		case SHORT_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant >>= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_short_constant >>= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant >>= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_short_constant >>= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_short_constant >>= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant >>= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_short_constant >>= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant >>= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_short_constant >>= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant right shift operation\n");
					exit(1);
			}

			break;
			

		case SHORT_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant >>= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_short_constant >>= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant >>= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_short_constant >>= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_short_constant >>= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant >>= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_short_constant >>= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant >>= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_short_constant >>= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant right shift operation\n");
					exit(1);
			}

			break;

		case CHAR_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.char_constant >>= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.char_constant >>= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.char_constant >>= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.char_constant >>= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.char_constant >>= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.char_constant >>= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.char_constant >>= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.char_constant >>= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.char_constant >>= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant right shift operation\n");
					exit(1);
			}

			break;

		/**
		 * Special case with our stack passed parameter offset. We can only use the constant adjustment,
		 * not the actual constant itself because we don't know what it is yet. We guarantee that this
		 * will always be constant1
		 */
		case STACK_PASSED_PARAM_OFFSET:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_adjustment >>= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_adjustment >>= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_adjustment >>= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_adjustment >>= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_adjustment >>= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_adjustment >>= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_adjustment >>= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_adjustment >>= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_adjustment >>= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant addition operation\n");
					exit(1);
			}

			break;

		default:
			printf("Fatal internal compiler error: Unsupported constant right shift operation\n");
			exit(1);
	}
}


/**
 * Emit the left shift of two given constants. The result will overwrite the first constant given
 *
 * The result will be: constant1 = constant1 << constant2
 */
void left_shift_constants(three_addr_const_t* constant1, three_addr_const_t* constant2){
	switch(constant1->const_type){
		case INT_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant <<= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_integer_constant <<= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant <<= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_integer_constant <<= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_integer_constant <<= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant <<= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_integer_constant <<= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_integer_constant <<= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_integer_constant <<= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant left shift operation\n");
					exit(1);
			}

			break;

		case INT_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant <<= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_integer_constant <<= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant <<= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_integer_constant <<= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_integer_constant <<= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant <<= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_integer_constant <<= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_integer_constant <<= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_integer_constant <<= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant left shift operation\n");
					exit(1);
			}

			break;

		case BYTE_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant <<= constant2->constant_value.unsigned_integer_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_byte_constant <<= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant <<= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_byte_constant <<= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_byte_constant <<= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant <<= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_byte_constant <<= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_byte_constant <<= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_byte_constant <<= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant left shift operation\n");
					exit(1);
			}
			
			break;

		case BYTE_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant <<= constant2->constant_value.unsigned_integer_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_byte_constant <<= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant <<= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_byte_constant <<= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_byte_constant <<= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant <<= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_byte_constant <<= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_byte_constant <<= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_byte_constant <<= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant left shift operation\n");
					exit(1);
			}
			
			break;

		case LONG_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant <<= constant2->constant_value.unsigned_integer_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_long_constant <<= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant <<= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_long_constant <<= constant2->constant_value.signed_integer_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_long_constant <<= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant <<= constant2->constant_value.unsigned_short_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_long_constant <<= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_long_constant <<= constant2->constant_value.unsigned_byte_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_long_constant <<= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant left shift operation\n");
					exit(1);
			}
			
			break;

		case LONG_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant <<= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_long_constant <<= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant <<= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_long_constant <<= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_long_constant <<= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant <<= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_long_constant <<= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_long_constant <<= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_long_constant <<= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant left shift operation\n");
					exit(1);
			}

			break;

		case SHORT_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant <<= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.signed_short_constant <<= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant <<= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.signed_short_constant <<= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.signed_short_constant <<= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant <<= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.signed_short_constant <<= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.signed_short_constant <<= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.signed_short_constant <<= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant left shift operation\n");
					exit(1);
			}

			break;
			

		case SHORT_CONST_FORCE_U:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant <<= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.unsigned_short_constant <<= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant <<= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.unsigned_short_constant <<= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.unsigned_short_constant <<= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant <<= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.unsigned_short_constant <<= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.unsigned_short_constant <<= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.unsigned_short_constant <<= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant left shift operation\n");
					exit(1);
			}

			break;

		case CHAR_CONST:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_value.char_constant <<= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_value.char_constant <<= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_value.char_constant <<= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_value.char_constant <<= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_value.char_constant <<= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_value.char_constant <<= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_value.char_constant <<= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_value.char_constant <<= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_value.char_constant <<= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant left shift operation\n");
					exit(1);
			}

			break;

		/**
		 * Special case with our stack passed parameter offset. We can only use the constant adjustment,
		 * not the actual constant itself because we don't know what it is yet. We guarantee that this
		 * will always be constant1
		 */
		case STACK_PASSED_PARAM_OFFSET:
			switch(constant2->const_type){
				case LONG_CONST_FORCE_U:
					constant1->constant_adjustment <<= constant2->constant_value.unsigned_long_constant;
					break;
				case LONG_CONST:
					constant1->constant_adjustment <<= constant2->constant_value.signed_long_constant;
					break;
				case INT_CONST_FORCE_U:
					constant1->constant_adjustment <<= constant2->constant_value.unsigned_integer_constant;
					break;
				case INT_CONST:
					constant1->constant_adjustment <<= constant2->constant_value.signed_integer_constant;
					break;
				case BYTE_CONST:
					constant1->constant_adjustment <<= constant2->constant_value.signed_byte_constant;
					break;
				case BYTE_CONST_FORCE_U:
					constant1->constant_adjustment <<= constant2->constant_value.unsigned_byte_constant;
					break;
				case SHORT_CONST:
					constant1->constant_adjustment <<= constant2->constant_value.signed_short_constant;
					break;
				case SHORT_CONST_FORCE_U:
					constant1->constant_adjustment <<= constant2->constant_value.unsigned_short_constant;
					break;
				case CHAR_CONST:
					constant1->constant_adjustment <<= constant2->constant_value.char_constant;
					break;
				default:
					printf("Fatal internal compiler error: Unsupported constant addition operation\n");
					exit(1);
			}

			break;

		default:
			printf("Fatal internal compiler error: Unsupported constant left shift operation\n");
			exit(1);
	}
}


/**
 * Logical or two constants. The result is always stored in constant1
 */
void logical_or_constants(three_addr_const_t* constant1, three_addr_const_t* constant2){
	//Determine if they are 0 or not
	u_int8_t const_1_0 = is_constant_value_zero(constant1);
	u_int8_t const_2_0 = is_constant_value_zero(constant2);

	//Go through the 4 cases in the truth table
	if(const_1_0 == TRUE){
		/* 0 || (non-zero) = 1 */
		if(const_2_0 == FALSE){
			constant1->constant_value.unsigned_long_constant = 1;
		/* 0 || 0 = 0 */
		} else {
			constant1->constant_value.unsigned_long_constant = 0;
		}

	//This is non-zero, the other one is irrelevant
	} else {
		constant1->constant_value.unsigned_long_constant = 1;
	}
}


/**
 * Logical and two constants. The result is always stored in constant1
 */
void logical_and_constants(three_addr_const_t* constant1, three_addr_const_t* constant2){
	//Determine if they are 0 or not
	u_int8_t const_1_0 = is_constant_value_zero(constant1);
	u_int8_t const_2_0 = is_constant_value_zero(constant2);

	//If this one is 0, the other one's result is irrelevant
	if(const_1_0 == TRUE){
		constant1->constant_value.unsigned_long_constant = 0;

	//Nonzero
	} else {
		/* (non-zero) && (non-zero) = 1 */
		if(const_2_0 == FALSE){
			constant1->constant_value.unsigned_long_constant = 1;
		/* (non-zero) && 0 = 0 */
		} else {
			constant1->constant_value.unsigned_long_constant = 0;
		}
	}
}


/**
 * select the appropriate branch statement given the circumstances, including operand and signedness
 */
branch_type_t select_appropriate_branch_statement(ollie_token_t op, branch_category_t branch_type, u_int8_t is_signed){
	//Let's see what we have here
	switch(op){
		case G_THAN:
			if(branch_type == BRANCH_CATEGORY_INVERSE){
				if(is_signed == TRUE){
					//Signed version
					return BRANCH_LE;
				} else {
					//Unsigned version
					return BRANCH_BE;
				}
			} else {
				if(is_signed == TRUE){
					//Signed version
					return BRANCH_G;
				} else {
					//Unsigned version
					return BRANCH_A;
				}
			}
		case L_THAN:
			if(branch_type == BRANCH_CATEGORY_INVERSE){
				if(is_signed == TRUE){
					//Signed version
					return BRANCH_GE;
				} else {
					//Unsigned version
					return BRANCH_AE;
				}
			} else {
				if(is_signed == TRUE){
					//Signed version
					return BRANCH_L;
				} else {
					//Unsigned version
					return BRANCH_B;
				}
			}
		case L_THAN_OR_EQ:
			if(branch_type == BRANCH_CATEGORY_INVERSE){
				if(is_signed == TRUE){
					//Signed version
					return BRANCH_G;
				} else {
					//Unsigned version
					return BRANCH_A;
				}
			} else {
				if(is_signed == TRUE){
					//Signed version
					return BRANCH_LE;
				} else {
					//Unsigned version
					return BRANCH_BE;
				}
			}
		case G_THAN_OR_EQ:
			if(branch_type == BRANCH_CATEGORY_INVERSE){
				if(is_signed == TRUE){
					//Signed version
					return BRANCH_L;
				} else {
					//Unsigned version
					return BRANCH_B;
				}
			} else {
				if(is_signed == TRUE){
					//Signed version
					return BRANCH_GE;
				} else {
					//Unsigned version
					return BRANCH_AE;
				}
			}
		case DOUBLE_EQUALS:
			if(branch_type == BRANCH_CATEGORY_INVERSE){
				return BRANCH_NE;
			} else {
				return BRANCH_E;
			}
		case NOT_EQUALS:
			if(branch_type == BRANCH_CATEGORY_INVERSE){
				return BRANCH_E;
			} else {
				return BRANCH_NE;
			}

		//Logical not is *TRUE* when the value is zero, and not
		//true when the value isn't zero
		case EXCLAMATION:
			if(branch_type == BRANCH_CATEGORY_INVERSE){
				return BRANCH_NZ;
			} else {
				return BRANCH_Z;
			}

		//If we get here, it was some kind of
		//non relational operator. In this case,
		//we default to 0 = false non zero = true
		default:
			if(branch_type == BRANCH_CATEGORY_INVERSE){
				return BRANCH_Z;
			} else {
				return BRANCH_NZ;
			}
	}
}


/**
 * Get the estimated cycle count for a given instruction. This count
 * is of course estimated, we cannot know for sure
 */
u_int32_t get_estimated_cycle_count(instruction_t* instruction){
	switch(instruction->instruction_type){
		case MULQ:
		case MULL:
		case MULW:
		case MULB:
			return UNSIGNED_INT_MULTIPLY_CYCLE_COUNT;
		case IMULQ:
		case IMULW:
		case IMULL:
		case IMULB:
			return SIGNED_INT_MULTIPLY_CYCLE_COUNT;
		case DIVQ:
		case DIVL:
		case DIVW:
		case DIVB:
			return UNSIGNED_INT_DIVIDE_CYCLE_COUNT;
		case IDIVQ:
		case IDIVL:
		case IDIVW:
		case IDIVB:
			return SIGNED_INT_DIVIDE_CYCLE_COUNT;
		/**
		 * For moves, we have to account for the differences
		 * in expense between loading and storing and just regular
		 * moves
		 */
		case MOVL:
		case MOVQ:
		case MOVB:
		case MOVW:
		case MOVDQU:
		case MOVDQA:
		case MOVSBL:
		case MOVSBW:
		case MOVSBQ:
		case MOVZBL:
		case MOVZBW:
		case MOVZBQ:
		case MOVSWL:
		case MOVSWQ:
		case MOVZWL:
		case MOVZWQ:
		case MOVSLQ:
			//Now go based on how we are hitting memory
			switch(instruction->memory_access_type){
				//Loads are typically more expensive than
				//stores
				case READ_FROM_MEMORY:
					return LOAD_CYCLE_COUNT;
				case WRITE_TO_MEMORY:
					return STORE_CYCLE_COUNT;
				//Register moves are the cheapest of all
				default:
					return DEFAULT_CYCLE_COUNT;
			}

		//By default we assume the default
		default:
			return DEFAULT_CYCLE_COUNT;
	}

}


/**
 * Are two variables equal? A helper method for searching
 */
u_int8_t variables_equal(three_addr_var_t* a, three_addr_var_t* b){
	//Easy way to tell here
	if(a == NULL || b == NULL){
		return FALSE;
	}

	//Another easy way to tell
	if(a->variable_type != b->variable_type){
		return FALSE;
	}

	/**
	 * Temporary variables never has SSA generations so
	 * comparing by that would be useless. We just compare
	 * by variable ID
	 */
	if(a->variable_type == VARIABLE_TYPE_TEMP){
		return a->variable_id == b->variable_id ? TRUE : FALSE;

	//Otherwise, we're comparing two non-temp variables
	} else {
		/**
		 * First check - if the IDs are different
		 * then these cannot be the same
		 */
		if(a->variable_id != b->variable_id){
			return FALSE;
		}

		/**
		 * Second check - we care about SSA equality
		 * for the check so they must have the same
		 * SSA generation
		 */
		return a->ssa_generation == b->ssa_generation ? TRUE :  FALSE;
	}
}


/**
 * Are two variables equal regardless of their SSA level? 
 * 
 * For variables to be equal they must share the same variable type
 * and variable identifier. Since this is the no_ssa permutation we
 * will not look at their SSA levels
 *
 * Comparing with a NULL variable will always return false
 */
u_int8_t variables_equal_no_ssa(three_addr_var_t* a, three_addr_var_t* b){
	//Easy way to tell here
	if(a == NULL || b == NULL){
		return FALSE;
	}

	//Another easy way to tell
	if(a->variable_type != b->variable_type){
		return FALSE;
	}

	/**
	 * Since we do not care about SSA generations, we can 
	 * just compare their unique IDs and be done
	 */
	return a->variable_id == b->variable_id ? TRUE : FALSE;
}


/**
 * Deallocate the variable portion of a three address code
*/
void three_addr_var_dealloc(three_addr_var_t* var){
	//Null check as appropriate
	if(var != NULL){
		free(var);
	}
}

/**
 * Dellocate the constant portion of a three address code
 */
void three_addr_const_dealloc(three_addr_const_t* constant){
	//Null check as appropriate
	if(constant != NULL){
		free(constant);
	}
}


/**
 * Deallocate the entire three address code statement
*/
void instruction_dealloc(instruction_t* stmt){
	//If the statement is null we bail out
	if(stmt == NULL){
		return;
	}

	//Free the overall stmt -- variables handled elsewhere
	free(stmt);
}
